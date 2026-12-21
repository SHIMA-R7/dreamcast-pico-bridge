#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "pico/multicore.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "link.pio.h"
#include "hardware/dma.h"
#include "hardware/uart.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
static uint8_t txbuf[2][16384] __attribute__((aligned(4))),rxbuf[2][16384] __attribute__((aligned(4)));
static volatile uint32_t errors=0,jobSeq=0,checkedSeq=0;static volatile bool job=false,done=true,lastGood=true;
static uint32_t crcTable[256];
static void crcInit(){for(uint32_t i=0;i<256;i++){uint32_t c=i;for(int j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320u);crcTable[i]=c;}}
static uint32_t crc32(const uint8_t *p,size_t n){uint32_t c=~0u;for(size_t i=0;i<n;i++)c=crcTable[(c^p[i])&255]^(c>>8);return ~c;}
static void put32(uint8_t *p,uint32_t v){memcpy(p,&v,4);}
static uint32_t get32(const uint8_t *p){uint32_t v;memcpy(&v,p,4);return v;}
static void makeFrame(uint8_t *p,uint32_t seq,uint32_t errors,uint8_t seed){put32(p,0x314b4e4c);put32(p+4,seq);put32(p+8,errors);put32(p+12,0);size_t i=16;for(;i+8<=16380;i+=8){uint8_t v=(uint8_t)(i*17+(i>>3)+seq*13+seed);p[i+0]=(uint8_t)(v+0);p[i+1]=(uint8_t)(v+17);p[i+2]=(uint8_t)(v+34);p[i+3]=(uint8_t)(v+51);p[i+4]=(uint8_t)(v+68);p[i+5]=(uint8_t)(v+85);p[i+6]=(uint8_t)(v+102);p[i+7]=(uint8_t)(v+119);}for(;i<16380;i++)p[i]=(uint8_t)(i*17+(i>>3)+seq*13+seed);put32(p+16380,crc32(p,16380));}
static bool checkFrame(const uint8_t *p,uint8_t seed){if(get32(p)!=0x314b4e4c || get32(p+16380)!=crc32(p,16380))return false;uint32_t seq=get32(p+4);size_t i=16;for(;i+8<=16380;i+=8){uint8_t v=(uint8_t)(i*17+(i>>3)+seq*13+seed);if(p[i+0]!=(uint8_t)(v+0))return false;if(p[i+1]!=(uint8_t)(v+17))return false;if(p[i+2]!=(uint8_t)(v+34))return false;if(p[i+3]!=(uint8_t)(v+51))return false;if(p[i+4]!=(uint8_t)(v+68))return false;if(p[i+5]!=(uint8_t)(v+85))return false;if(p[i+6]!=(uint8_t)(v+102))return false;if(p[i+7]!=(uint8_t)(v+119))return false;}for(;i<16380;i++)if(p[i]!=(uint8_t)(i*17+(i>>3)+seq*13+seed))return false;return true;}

static uint8_t uartRing[65536];static volatile uint32_t rxHead=0,rxTail=0,rxDropped=0;
static void uartRxIrq(){while(uart_is_readable(uart0)){uint8_t b=uart_getc(uart0);uint32_t h=rxHead;if(h-rxTail<65536){uartRing[h&65535]=b;__dmb();rxHead=h+1;}else rxDropped++;}}
static volatile bool dcUart=false;static volatile uint32_t dcBaud=0;
static void dcRelease(){irq_set_enabled(UART0_IRQ,false);if(dcUart)uart_deinit(uart0);rxHead=rxTail=rxDropped=0;dcUart=false;dcBaud=0;for(int p=16;p<=19;p++){gpio_init(p);gpio_set_dir(p,GPIO_IN);gpio_disable_pulls(p);}}
static void rpcFrame(uint8_t *out,uint32_t seq,const uint8_t *in){
 uint32_t op=get32(in+12),arg=get32(in+8),status=0,count=0;memset(out,0,16384);put32(out,0x314b4e4c);put32(out+4,seq);put32(out+8,errors);put32(out+12,op|0x80000000);put32(out+16,get32(in+4));uint8_t *data=out+28;
 if(op==1 && arg==57600){dcRelease();gpio_put(19,0);gpio_set_dir(19,GPIO_OUT);dcBaud=uart_init(uart0,57600);uart_set_format(uart0,8,1,UART_PARITY_NONE);uart_set_hw_flow(uart0,false,false);gpio_set_function(16,GPIO_FUNC_UART);gpio_set_function(17,GPIO_FUNC_UART);dcUart=true;irq_set_exclusive_handler(UART0_IRQ,uartRxIrq);irq_set_enabled(UART0_IRQ,true);uart_set_irq_enables(uart0,true,false);put32(data,dcBaud);count=4;}
 else if(op==4){dcRelease();}
 else if(op==6){put32(data,dcUart);put32(data+4,dcBaud);put32(data+8,rxHead-rxTail);put32(data+12,rxDropped);count=16;}
 else if(!dcUart)status=2;
 else if(op==2 && arg<=16360){uart_write_blocking(uart0,in+16,arg);uart_tx_wait_blocking(uart0);put32(data,arg);count=4;}
 else if(op==3 && arg<=4096 && get32(in+16)<=2000){uint64_t until=time_us_64()+1000ull*get32(in+16);while(count<arg && time_us_64()<until){while(count<arg && rxTail!=rxHead){uint32_t t=rxTail;data[count++]=uartRing[t&65535];__dmb();rxTail=t+1;}tight_loop_contents();}}
 else if(op==5){uint32_t saved=save_and_disable_interrupts();while(uart_is_readable(uart0))(void)uart_getc(uart0);rxHead=rxTail=rxDropped=0;restore_interrupts(saved);}
 else if(op==7 && (arg==57600 || arg==781250 || arg==1562500)){dcBaud=uart_set_baudrate(uart0,arg);put32(data,dcBaud);count=4;}
 else status=1;
 put32(out+20,status);put32(out+24,count);put32(out+16380,crc32(out,16380));
}
static void worker(){while(1){if(!job){tight_loop_contents();continue;}__dmb();uint32_t q=jobSeq;uint slot=(q+1)&1;bool handled=false;
 if(q){const uint8_t *in=rxbuf[slot];uint32_t op=get32(in+12);
  if(op){lastGood=get32(in)==0x314b4e4c && get32(in+16380)==crc32(in,16380);if(lastGood){rpcFrame(txbuf[slot],q+1,in);handled=true;}}
  else lastGood=checkFrame(in,0x53);
  if(!lastGood)errors++;checkedSeq=q-1;
 }
 if(!handled)makeFrame(txbuf[slot],q+1,errors,0xa7);__dmb();job=false;done=true;
}}
int main(){
 crcInit();
 for(int pin=16;pin<=19;pin++){gpio_init(pin);gpio_set_dir(pin,GPIO_IN);gpio_disable_pulls(pin);}
 gpio_init(14);gpio_set_dir(14,GPIO_OUT);gpio_put(14,0);
 stdio_init_all();set_sys_clock_khz(133000,true);
 PIO pio=pio1;uint sm=0,tsm=1;uint offset=pio_add_program(pio,&link_rx_program);uint toffset=pio_add_program(pio,&link_tx_program);
 for(int pin=10;pin<=12;pin++)pio_gpio_init(pio,pin);
 gpio_init(13);gpio_set_dir(13,GPIO_IN);gpio_pull_up(13);gpio_pull_down(10);
 pio_sm_config cfg=link_rx_program_get_default_config(offset);sm_config_set_out_pins(&cfg,11,1);sm_config_set_in_pins(&cfg,12);
 sm_config_set_out_shift(&cfg,false,true,8);sm_config_set_in_shift(&cfg,false,true,8);sm_config_set_clkdiv(&cfg,1);
 pio_sm_config tcfg=link_tx_program_get_default_config(toffset);sm_config_set_out_pins(&tcfg,11,1);sm_config_set_out_shift(&tcfg,false,true,8);sm_config_set_clkdiv(&tcfg,1);
 pio_sm_set_consecutive_pindirs(pio,sm,10,1,false);pio_sm_set_consecutive_pindirs(pio,tsm,11,1,true);pio_sm_set_consecutive_pindirs(pio,sm,12,1,false);
 hw_set_bits(&pio->input_sync_bypass,(1u<<10)|(1u<<12));
 int rd=dma_claim_unused_channel(true),td=dma_claim_unused_channel(true);
 uint32_t seq=0;char id[2*PICO_UNIQUE_BOARD_ID_SIZE_BYTES+1];pico_get_unique_board_id_string(id,sizeof(id));
 makeFrame(txbuf[0],0,0,0xa7);multicore_launch_core1(worker);
 while(1){
  uint8_t *tx=txbuf[seq&1],*rx=rxbuf[seq&1];
  pio_sm_set_enabled(pio,sm,false);pio_sm_clear_fifos(pio,sm);pio_sm_restart(pio,sm);pio_sm_init(pio,sm,offset,&cfg);
  pio_sm_set_enabled(pio,tsm,false);pio_sm_clear_fifos(pio,tsm);pio_sm_restart(pio,tsm);pio_sm_init(pio,tsm,toffset,&tcfg);
  dma_channel_config rc=dma_channel_get_default_config(rd);channel_config_set_transfer_data_size(&rc,DMA_SIZE_8);channel_config_set_read_increment(&rc,false);channel_config_set_write_increment(&rc,true);channel_config_set_dreq(&rc,pio_get_dreq(pio,sm,false));
  dma_channel_config tc=dma_channel_get_default_config(td);channel_config_set_transfer_data_size(&tc,DMA_SIZE_8);channel_config_set_read_increment(&tc,true);channel_config_set_write_increment(&tc,false);channel_config_set_dreq(&tc,pio_get_dreq(pio,tsm,true));
  dma_channel_configure(rd,&rc,rx,&pio->rxf[sm],16384,false);dma_channel_configure(td,&tc,&pio->txf[tsm],tx,16384,false);
  dma_start_channel_mask((1u<<rd)|(1u<<td));pio_set_sm_mask_enabled(pio,(1u<<sm)|(1u<<tsm),true);
  done=false;jobSeq=seq;__dmb();job=true;gpio_put(14,1);
  while(dma_channel_is_busy(rd)||dma_channel_is_busy(td)){
   int c=getchar_timeout_us(0);if(c=='?')printf("LINK pico_dc_wifi_bridge id=%s seq=%lu errors=%lu rd=%lu td=%lu pc=%lu dbg=%08lx CS=%d CLK=%d DC_UART=%d\n",id,(unsigned long)seq,(unsigned long)errors,(unsigned long)dma_channel_hw_addr(rd)->transfer_count,(unsigned long)dma_channel_hw_addr(td)->transfer_count,(unsigned long)pio_sm_get_pc(pio,sm),(unsigned long)pio->fdebug,gpio_get(13),gpio_get(10),dcUart);
   tight_loop_contents();
  }
  pio_set_sm_mask_enabled(pio,(1u<<sm)|(1u<<tsm),false);gpio_put(14,0);while(!gpio_get(13))tight_loop_contents();
  while(!done)tight_loop_contents();__dmb();bool good=lastGood;
  if(seq%64==0 || !good)printf("LINK seq=%lu checked_seq=%lu rx_ok=%d errors=%lu id=%s\n",(unsigned long)seq,(unsigned long)checkedSeq,good,(unsigned long)errors,id);
  seq++;
 }
}
