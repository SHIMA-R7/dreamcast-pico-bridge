#include <hardware/pio.h>
#include <hardware/dma.h>
#include "spi_rx.pio.h"
#define FRAME_SIZE (65536+20)
static uint8_t spi_data[2][FRAME_SIZE];
static volatile uint32_t spi_state[2];
static volatile bool spi_requested, spi_active, spi_stop;
static uint spi_current, spi_offset, spi_usb_slot;
static int spi_dma;
static const uint spi_sm = 0;
static uint64_t spi_low_until;
static uint32_t spi_frames;
static void spi_start_dma(uint slot) {
    spi_state[slot]=1; __dmb();
    dma_channel_config cfg=dma_channel_get_default_config(spi_dma);
    channel_config_set_transfer_data_size(&cfg,DMA_SIZE_8);
    channel_config_set_read_increment(&cfg,false);
    channel_config_set_write_increment(&cfg,true);
    channel_config_set_dreq(&cfg,pio_get_dreq(pio0,spi_sm,false));
    channel_config_set_high_priority(&cfg,true);
    dma_channel_configure(spi_dma,&cfg,spi_data[slot],&pio0->rxf[spi_sm],FRAME_SIZE,true);
    spi_current=slot;
    gpio_put(16,1);
}
static void spi_begin(void) {
    irq_set_enabled(UART0_IRQ,false);
    uart_set_irq_enables(uart0,false,false);
    uart_deinit(uart0);
    gpio_init(19); gpio_set_dir(19,GPIO_IN); gpio_pull_down(19);
    gpio_init(16); gpio_set_dir(16,GPIO_OUT); gpio_put(16,0);
    pio_gpio_init(pio0,17);
    pio_gpio_init(pio0,19);
    pio_sm_set_consecutive_pindirs(pio0,spi_sm,17,1,false);
    pio_sm_set_consecutive_pindirs(pio0,spi_sm,19,1,false);
    uint offset=pio_add_program(pio0,&spi_rx_program);
    pio_sm_config cfg=spi_rx_program_get_default_config(offset);
    sm_config_set_in_pins(&cfg,17);
    sm_config_set_in_shift(&cfg,false,true,8);
    sm_config_set_fifo_join(&cfg,PIO_FIFO_JOIN_RX);
    pio_sm_init(pio0,spi_sm,offset,&cfg);
    spi_dma=dma_claim_unused_channel(true);
    spi_state[0]=spi_state[1]=0;
    spi_usb_slot=0; spi_offset=0; spi_frames=0;
    spi_active=true; __dmb();
    pio_sm_set_enabled(pio0,spi_sm,true);
    sleep_ms(100);
    spi_start_dma(0);
}
static void spi_poll(void) {
    if(spi_stop) {
        if(spi_active) { dma_channel_abort(spi_dma); pio_sm_set_enabled(pio0,spi_sm,false); gpio_put(16,0); }
        return;
    }
    if(!spi_active) { if(spi_requested) spi_begin(); return; }
    if(spi_state[spi_current]==1 && !dma_channel_is_busy(spi_dma)) {
        __dmb(); spi_state[spi_current]=2; spi_frames++;
        gpio_put(16,0); spi_low_until=time_us_64()+50;
    }
    if(spi_state[spi_current]!=1 && time_us_64()>=spi_low_until) {
        uint next=spi_current^1;
        if(spi_state[next]==0) spi_start_dma(next);
    }
}
static void spi_usb_send(void) {
    if(spi_state[spi_usb_slot]!=2) return;
    __dmb();
    uint n=tud_cdc_n_write_available(0);
    if(n>FRAME_SIZE-spi_offset) n=FRAME_SIZE-spi_offset;
    if(n) spi_offset+=tud_cdc_n_write(0,spi_data[spi_usb_slot]+spi_offset,n);
    tud_cdc_n_write_flush(0);
    if(spi_offset==FRAME_SIZE) {
        spi_offset=0; __dmb(); spi_state[spi_usb_slot]=0; spi_usb_slot^=1;
    }
}
static void spi_control(void) {
    static char cmd[32]; static uint pos;
    while(tud_cdc_n_available(1)) {
        char ch; if(tud_cdc_n_read(1,&ch,1)!=1) break;
        if(ch=='\n') {
            cmd[pos]=0;
            if(strcmp(cmd,"SPI STOP")==0) spi_stop=true;
            if(strcmp(cmd,"SPI ARM")==0 && !spi_requested) {
                spi_requested=true;
                tud_cdc_n_write_str(1,"SPI ARM accepted\n");
            }
            if(strcmp(cmd,"STATUS")==0) tud_cdc_n_write_str(1,spi_active ? "SPI\n" : "UART\n");
            pos=0; tud_cdc_n_write_flush(1);
        } else if(ch!='\r' && pos<sizeof(cmd)-1) cmd[pos++]=ch;
    }
}
