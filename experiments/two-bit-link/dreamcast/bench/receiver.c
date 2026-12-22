/* GPL-2.0-or-later. SCIF pin-controlled synchronous image receiver. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define R16(a) (*(volatile u16 *)(a))
#define R8(a) (*(volatile u8 *)(a))
#define SCR R16(0xffe80008)
#define FSR R16(0xffe80010)
#define FCR R16(0xffe80018)
#define PORT R16(0xffe80020)
#define MODE R16(0xffe80000)
#define LSR R16(0xffe80024)
#define PORT_IDLE 0x83u /* RTS output low, CTS input, TXD output high. */
#define PORT_READY 0xc3u /* RTS high clocks two data bits. */
extern int check_cable(void);
extern void init_video(int,int),clrscr(int),draw_string(int,int,const char*,int);
static u8 packet[1040] __attribute__((aligned(32)));
static u32 table[256];
static u32 fail_stage,fail_byte,fail_bit,fail_port;
static u32 first_grant_limit=200000000u;
static u8 uart_recv(void){while(!(FSR&2));u8 b=R8(0xffe80014);FSR&=0xfffd;return b;}
static int uart_send(u8 b){
 for(volatile u32 timeout=0;timeout<200000000;timeout++){
  if(FSR&0x20){R8(0xffe8000c)=b;FSR&=0xff9f;return 1;}
 }
 return 0;
}
static int send32(u32 v){for(int i=0;i<4;i++)if(!uart_send(v>>(i*8)))return 0;return 1;}
static u32 recv32(void){u32 v=0;for(int i=0;i<4;i++)v|=(u32)uart_recv()<<(i*8);return v;}
static u32 word(const u8 *p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static __attribute__((always_inline)) inline void settle_high(void){__asm__ volatile(".rept 4\n nop\n .endr" ::: "memory");}
static __attribute__((always_inline)) inline void settle_low(void){__asm__ volatile(".rept 4\n nop\n .endr" ::: "memory");}
static __attribute__((noinline,noclone)) void settle_start(void){__asm__ volatile(".rept 512\n nop\n .endr" ::: "memory");}
static __attribute__((noinline,noclone)) void settle_byte(void){__asm__ volatile(".rept 32\n nop\n .endr" ::: "memory");}
static int wait_rx_level_limit(int high,u32 limit){
 for(volatile u32 timeout=0;timeout<limit;timeout++)
  if(!!(PORT&1)==!!high)return 1;
 return 0;
}
static int wait_rx_level(int high){return wait_rx_level_limit(high,200000000u);}
static int wait_pair_level(int high,u32 limit){
 for(volatile u32 timeout=0;timeout<limit;timeout++){
  u16 sample=PORT&0x11u;
  if(high?sample==0x11u:sample==0u)return 1;
 }
 return 0;
}
static void restore_uart(void){
 SCR=0;PORT=0;FCR=6;FCR=0;MODE=0;SCR=0x30;
}
#define READ_PAIR(v) do { u16 sample=PORT;PORT=PORT_READY;settle_high();PORT=PORT_IDLE;settle_low();(v)=((v)<<2)|((sample&1u)<<1)|((sample>>4)&1u); } while(0)
static int sync_read(u8 *dst,u32 n){
 while(n){u32 burst=n>2048?2048:n;
  PORT=PORT_IDLE;PORT=PORT_READY;
  if(!wait_pair_level(1,first_grant_limit)){fail_stage=1;fail_byte=0;fail_bit=0;fail_port=PORT;return 0;}
  PORT=PORT_IDLE;
  if(!wait_pair_level(0,200000000u)){fail_stage=3;fail_byte=0;fail_bit=0;fail_port=PORT;return 0;}
  PORT=PORT_READY;settle_start();PORT=PORT_IDLE;settle_start();
  /* Prime the first PIO symbol; the first byte on the wire is a preamble. */
  PORT=PORT_READY;settle_high();PORT=PORT_IDLE;settle_low();
  for(u32 i=0;i<=burst;i++){
   u32 b=0;
   u32 guard=0;READ_PAIR(guard);
   READ_PAIR(b);READ_PAIR(b);READ_PAIR(b);READ_PAIR(b);
   if(i)*dst++=(u8)b; /* i=0 is the synchronization preamble. */
  }
  PORT=PORT_IDLE;
  if(!wait_pair_level(0,200000000u)){fail_stage=2;fail_byte=burst;fail_bit=0;fail_port=PORT;return 0;}
  n-=burst;
 }
 return 1;
}
void c_start(void){
 for(u32 i=0;i<256;i++){u32 c=i;for(int j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320u);table[i]=c;}
 init_video(check_cable(),1);clrscr(0x0841);draw_string(32,24,"Pico / SCIF 1024-byte CRC test",0xffff);
 send32(0x33594452); /* RDY3, initially UART */
 if(recv32()!=0x334e5953)for(;;); /* SYN3 */
 send32(0x334d5241); /* ARM3 */
 for(volatile u32 timeout=0;!(FSR&0x40) && timeout<2000000;timeout++);
 /* Give the host time to switch Pico TXD from UART idle-high to PIO idle-low.
    A premature high was previously interpreted as a ready marker. */
 for(volatile u32 delay=0;delay<100000000;delay++);
 SCR=0;FCR=6;FCR=0;MODE=0;PORT=PORT_IDLE;
 /* Pico drives RXD low before we begin the burst. */
 if(!wait_rx_level(0)){restore_uart();return;}
#ifdef DIAG_HOLD_RTS
 PORT=PORT_READY;
 for(volatile u32 delay=0;delay<100000000;delay++);
 PORT=PORT_IDLE;
#endif
 u32 frames=0;
 for(;;){
  if(!sync_read(packet,sizeof(packet))){
   PORT=PORT_IDLE;SCR=0x20;send32(0x54554f54); /* TOUT */
   send32(fail_stage);send32(fail_byte);send32(fail_bit);send32(fail_port);
   for(volatile u32 timeout=0;!(FSR&0x40) && timeout<2000000;timeout++);
   restore_uart();return; /* Return to resident dcload after a stalled GPIO transfer. */
  }
  u32 expected=word(packet+12),crc=~0u;
  for(u32 i=16;i<sizeof(packet);i++)crc=table[(crc^packet[i])&255]^(crc>>8);
  crc=~crc;
  int valid=word(packet)==0x314b4e4c && word(packet+4)==frames+1 && word(packet+8)==1024 && crc==expected;
  if(!valid){
   SCR=0x20;send32(0x4c494146);
  }else{frames++;SCR=0x20;send32(0x454e4f44);}
  send32(crc);send32(frames);
  if(!valid){
   for(u32 i=0;i<16;i++)uart_send(packet[i]);
   for(u32 off=16;off<sizeof(packet);off+=512){
    u32 end=off+512;if(end>sizeof(packet))end=sizeof(packet);
    u32 part=~0u;
    for(u32 i=off;i<end;i++)part=table[(part^packet[i])&255]^(part>>8);
    send32(~part);
   }
   for(u32 i=0;i<sizeof(packet);i++)uart_send(packet[i]);
  }
  for(volatile u32 timeout=0;!(FSR&0x40) && timeout<2000000;timeout++);
  SCR=0;PORT=PORT_IDLE;
  first_grant_limit=20000000u;
 }
}
