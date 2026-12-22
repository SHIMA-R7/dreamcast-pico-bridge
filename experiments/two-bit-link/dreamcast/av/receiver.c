/* GPL-2.0-or-later. Full-screen RGB332 video and PCM8 audio over SCIF UART. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define R32(a) (*(volatile u32 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R8(a) (*(volatile u8 *)(a))
#define SMR R16(0xffe80000)
#define BRR R8(0xffe80004)
#define SCR R16(0xffe80008)
#define FSR R16(0xffe80010)
#define FCR R16(0xffe80018)
#define LSR R16(0xffe80024)
#define PORT R16(0xffe80020)
#define MODE R16(0xffe80000)
#define PORT_IDLE 0x83u
#define PORT_READY 0xc3u
#define AUDIO_CAPACITY (16000u*110u)
#define AUDIO_RING 32768u
#define AUDIO_HALF (AUDIO_RING/2)
#define SOUND_RAM (0xa0800000u+0x30000u)
#define SOUND_REG 0xa0700000u
extern int check_cable(void);
extern void init_video(int,int),clrscr(int),draw_string(int,int,const char*,int);
static u8 a[19200],b[19200],payload[19238],decoded[19238],mask[38],audio[AUDIO_CAPACITY];
static u8 sync_packet[12288];
static u8 *current=a,*stage=b;
static u16 palette[256];
static u32 table[256],flags,overruns;
static u32 audio_len,audio_loaded,audio_expected,audio_whole_crc;
static u32 audio_cursor,audio_running,audio_half,sound_initialized;
static u8 receive(void){
 u16 s;while(!((s=FSR)&2));flags|=s&0x9c;
 if(LSR&1){overruns++;LSR=0;}
 u8 v=R8(0xffe80014);FSR&=0xfffd;return v;
}
static void send(u8 v){while(!(FSR&0x20));R8(0xffe8000c)=v;FSR&=0xff9f;}
static u32 receive32(void){u32 v=0;for(int i=0;i<4;i++)v|=(u32)receive()<<(8*i);return v;}
static void send32(u32 v){for(int i=0;i<4;i++)send(v>>(8*i));}
static void reply(u32 magic,u32 value,u32 count){send32(magic);send32(value);send32(count);send32(flags);send32(overruns);}
static u32 word(const u8 *p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static __attribute__((always_inline)) inline void settle_high(void){__asm__ volatile(".rept 4\n nop\n .endr" ::: "memory");}
static __attribute__((always_inline)) inline void settle_low(void){__asm__ volatile(".rept 4\n nop\n .endr" ::: "memory");}
static __attribute__((noinline,noclone)) void settle_start(void){__asm__ volatile(".rept 512\n nop\n .endr" ::: "memory");}
static int wait_pair(int high,u32 limit){for(volatile u32 t=0;t<limit;t++){u16 s=PORT&0x11u;if(high?s==0x11u:s==0u)return 1;}return 0;}
#define READ_PAIR(v) do {u16 s=PORT;PORT=PORT_READY;settle_high();PORT=PORT_IDLE;settle_low();(v)=((v)<<2)|((s&1u)<<1)|((s>>4)&1u);}while(0)
static int sync_read(u8 *dst,u32 n){
 while(n){u32 burst=n>2048?2048:n;
  PORT=PORT_IDLE;PORT=PORT_READY;
  if(!wait_pair(1,200000000u))return 0;
  PORT=PORT_IDLE;if(!wait_pair(0,200000000u))return 0;
  PORT=PORT_READY;settle_start();PORT=PORT_IDLE;settle_start();
  PORT=PORT_READY;settle_high();PORT=PORT_IDLE;settle_low();
  for(u32 i=0;i<=burst;i++){u32 b=0,guard=0;READ_PAIR(guard);READ_PAIR(b);READ_PAIR(b);READ_PAIR(b);READ_PAIR(b);if(i)*dst++=(u8)b;}
  PORT=PORT_IDLE;if(!wait_pair(0,200000000u))return 0;
  n-=burst;
 }
 return 1;
}
static void restore_uart(void){SCR=0;PORT=0;FCR=6;FCR=0;MODE=0;SCR=0x30;}
static void drain_uart(void){for(volatile u32 t=0;!(FSR&0x40) && t<2000000u;t++);}
static u32 crc_data(const u8 *p,u32 n){u32 c=~0u;for(u32 i=0;i<n;i++)c=table[(c^p[i])&255]^(c>>8);return ~c;}
/* LZ4 raw block decoder. Returns 0 on malformed input or output overflow. */
static u32 lz4_decode(const u8 *src,u32 slen,u8 *dst,u32 cap){
 u32 si=0,di=0;
 while(si<slen){
  u32 token=src[si++],lit=token>>4,more=0;
  if(lit==15){do{if(si>=slen)return 0;more=src[si++];if(lit>cap-more)return 0;lit+=more;}while(more==255);}
  if(lit>slen-si || lit>cap-di)return 0;
  for(u32 i=0;i<lit;i++)dst[di++]=src[si++];
  if(si==slen)return di;
  if(slen-si<2)return 0;
  u32 offset=src[si]|((u32)src[si+1]<<8);si+=2;
  if(!offset || offset>di)return 0;
  u32 match=(token&15)+4;
  if((token&15)==15){do{if(si>=slen)return 0;more=src[si++];if(match>cap-more)return 0;match+=more;}while(more==255);}
  if(match>cap-di)return 0;
  for(u32 i=0;i<match;i++){dst[di]=dst[di-offset];di++;}
 }
 return 0;
}
static void speed(u32 rate){
 while(!(FSR&0x40));SCR=0;FCR=6;SMR=0;BRR=50000000u/(32u*rate)-1;
 for(volatile u32 i=0;i<100000;i++);
 FCR=12;FCR=8;R16(0xffe80020)=0;FSR=0x60;LSR=0;SCR=0x30;
 for(volatile u32 i=0;i<100000;i++);
}
/* KallistiOS SPU register sequence, operated directly from SH-4. The ARM core
   is stopped; only the AICA PCM voice and its 32 KiB looping ring are used. */
static void fifo_wait(void){while(R32(0xa05f688c)&17u);}
static void audio_fill(u32 offset){
 /* Match KOS g2_lock(): suspend G2 DMA and drain the SH-4/G2 FIFO before
    a sound-RAM PIO transfer. This receiver has no other G2 users/threads. */
 R32(0xa05f781c)=1;R32(0xa05f783c)=1;R32(0xa05f785c)=1;
 while(R32(0xa05f688c)&48u);
 volatile u32 *dst=(volatile u32 *)(SOUND_RAM+offset);
 for(u32 i=0;i<AUDIO_HALF/4;i++){
  if((i&7u)==0)fifo_wait();
  u32 word=0;
  for(u32 j=0;j<4;j++){
   u8 sample=audio_cursor<audio_len?audio[audio_cursor]:0;
   if(audio_cursor<audio_len)audio_cursor++;
   word|=(u32)sample<<(j*8);
  }
  dst[i]=word;
 }
 fifo_wait();
 R32(0xa05f781c)=0;R32(0xa05f783c)=0;R32(0xa05f785c)=0;
}
static u32 audio_position(void){
 R8(SOUND_REG+0x280d)=0;
 for(volatile u32 i=0;i<32;i++);
 return R32(SOUND_REG+0x2814)&0xffffu;
}
static void audio_poll(void){
 if(!audio_running)return;
 u32 half=(audio_position()>=AUDIO_HALF);
 if(half!=audio_half){audio_fill(audio_half?AUDIO_HALF:0);audio_half=half;}
}
static void audio_start(void){
 if(!sound_initialized){
  R32(SOUND_REG+0x2c00)|=1u; /* Stop ARM core */
  fifo_wait();R32(SOUND_REG+0x2800)=0;
  for(u32 ch=0;ch<64;ch++){
   if((ch&3u)==0)fifo_wait();
   R32(SOUND_REG+ch*0x80)=0x8000;
   R32(SOUND_REG+ch*0x80+20)=0x1f;
  }
  for(u32 off=4;off<0x80;off+=4){
   if((off&31u)==4)fifo_wait();
   R32(SOUND_REG+off)=0;
  }
  R32(SOUND_REG+20)=0x1f;
  fifo_wait();R32(0xa0800000)=0xeafffff8u;
  fifo_wait();R32(SOUND_REG+0x2800)=0x000f;
  R32(SOUND_REG+0x2c00)&=~1u; /* Start ARM idle program */
  sound_initialized=1;
 }else R32(SOUND_REG+0)=0x8000;
 audio_cursor=0;audio_fill(0);audio_fill(AUDIO_HALF);
 R32(SOUND_REG+8)=0;R32(SOUND_REG+12)=AUDIO_RING;
 /* KOS AICA frequency calculation: 16 kHz, 8-bit signed PCM. */
 u32 base=5644800u;int exp=7;
 while(16000u<base && exp>-8){base>>=1;exp--;}
 u32 mant=(16000u<<10)/base;
 R32(SOUND_REG+24)=((u32)exp<<11)|(mant&1023u);
 R32(SOUND_REG+36)=0x00000f00; /* center pan and full direct output */
 R32(SOUND_REG+40)=0x00000c24; /* LPF off and moderate voice volume */
 R32(SOUND_REG+16)=0x1f;
 R32(SOUND_REG+4)=0; /* sample base = 0x30000 */
 R32(SOUND_REG+0)=0xc000u|0x0200u|(1u<<7)|(0x30000u>>16);
 audio_half=0;audio_running=1;
}
static void draw_tile(u32 tile){
 volatile u16 *v=(volatile u16*)0xa5000000;
 u32 tx=(tile%20)*8,ty=(tile/20)*8;
 for(u32 y=ty;y<ty+8;y++)for(u32 x=tx;x<tx+8;x++){
  u16 p=palette[current[y*160+x]];u32 pos=(y*4)*640+x*4;
  for(u32 dy=0;dy<4;dy++){
   u32 row=pos+dy*640;
   v[row]=p;v[row+1]=p;v[row+2]=p;v[row+3]=p;
  }
 }
}
void c_start(void){
 R32(SOUND_REG+0)=0x8000; /* Stop any voice left by an earlier interrupted trial. */
 audio_len=audio_loaded=audio_expected=audio_cursor=audio_running=audio_half=sound_initialized=0;
 audio_whole_crc=~0u;
 flags=overruns=0;
 for(u32 i=0;i<256;i++){
  u32 c=i;for(int j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320u);table[i]=c;
  u32 r=i>>5,g=(i>>2)&7,bl=i&3;
  palette[i]=((r*31/7)<<11)|((g*63/7)<<5)|(bl*31/3);
 }
 init_video(check_cable(),1);clrscr(0x0841);draw_string(32,24,"Pico / RGB332 + PCM8",0xffff);
 send32(0x34594452);u32 frames=0;int valid=0,sync_mode=0;
 for(;;){
  u32 magic,mode,n,expected;
  if(sync_mode){
   if(!sync_read(sync_packet,2048)){SCR=0x20;send32(0x54554f54);drain_uart();restore_uart();return;}
   magic=word(sync_packet);
   if(magic==0x34444e45){ /* END4: stop audio, return to loader. */
    audio_running=0;if(sound_initialized){R32(SOUND_REG+0)=0x8000;fifo_wait();}
    SCR=0x20;reply(0x344f5452,1,frames);drain_uart();restore_uart();return;
   }
   mode=word(sync_packet+4);n=word(sync_packet+8);expected=word(sync_packet+12);
   u32 padded=(16+n+2047u)&~2047u;
   if(magic!=0x34494452 || n>sizeof(payload) || padded>sizeof(sync_packet)){
    SCR=0x20;reply(0x4c494146,n,frames);drain_uart();restore_uart();return;
   }
   if(padded>2048 && !sync_read(sync_packet+2048,padded-2048)){
    SCR=0x20;send32(0x54554f54);drain_uart();restore_uart();return;
   }
   for(u32 i=0;i<n;i++)payload[i]=sync_packet[16+i];
   SCR=0x20;flags=overruns=0;
   goto render_frame;
  }
  magic=receive32();
  if(magic==0x334e5953){ /* SYN3: video switches to Pico's 2-bit PIO link. */
   send32(0x334d5241);while(!(FSR&0x40));speed(57600);
   for(volatile u32 delay=0;delay<100000000;delay++);
   SCR=0;FCR=6;FCR=0;MODE=0;PORT=PORT_IDLE;
   if(!wait_pair(0,200000000u)){restore_uart();return;}
   sync_mode=1;continue;
  }
  if(magic==0x31445053){u32 rate=receive32();
   if(rate!=57600 && rate!=781250 && rate!=1562500){send32(0x31445245);continue;}
   send32(0x48435753);send32(rate);speed(rate);
   if(receive()=='P'){send32(0x54534146);send32(rate);}continue;
  }
  if(magic==0x34535541){ /* AUS4: audio length and whole-file CRC */
   u32 n=receive32(),expected=receive32();flags=overruns=0;
   if(sound_initialized){R32(SOUND_REG+0)=0x8000;fifo_wait();}
   audio_running=0;audio_len=audio_loaded=0;audio_expected=expected;
   audio_whole_crc=~0u;
   if(n && n<=AUDIO_CAPACITY){audio_len=n;reply(0x344b4341,n,0);}
   else reply(0x4c494146,n,0);
   continue;
  }
  if(magic==0x34445541){ /* AUD4: sequential PCM8 upload */
   u32 offset=receive32(),n=receive32(),expected=receive32();flags=overruns=0;
   int ok=n>0 && n<=16344 && offset==audio_loaded && offset+n<=audio_len;
   u32 crc=~0u,whole=audio_whole_crc;
   for(u32 i=0;i<n;i++){
    u8 v=receive();crc=table[(crc^v)&255]^(crc>>8);
    if(ok){audio[offset+i]=v;whole=table[(whole^v)&255]^(whole>>8);}
   }
   crc=~crc;
   if(ok && crc==expected && !flags && !overruns){audio_loaded+=n;audio_whole_crc=whole;reply(0x344b4f41,crc,audio_loaded);}
   else reply(0x4c494146,crc,audio_loaded);
   continue;
  }
  if(magic==0x34475541){ /* AUG4: verify and start AICA */
   flags=overruns=0;
   u32 crc=audio_loaded==audio_len?~audio_whole_crc:0;
   if(audio_len && crc==audio_expected){audio_start();reply(0x344f4741,crc,audio_len);}
   else reply(0x4c494146,crc,audio_loaded);
   continue;
  }
  if(magic==0x34585541){ /* AUX4: stop audio but retain uploaded PCM */
   flags=overruns=0;audio_running=0;
   if(sound_initialized){R32(SOUND_REG+0)=0x8000;fifo_wait();}
   reply(0x344f5841,0,audio_loaded);
   continue;
  }
  if(magic==0x34535141){ /* AQS4: AICA position, voice control, mixer, ARM */
   audio_poll();
   send32(0x34535141);send32(audio_position());
   send32(R32(SOUND_REG+0));send32(R32(SOUND_REG+0x2800));
   send32(R32(SOUND_REG+0x2c00));
   continue;
  }
  if(magic==0x34445141){ /* AQD4: route, volume, pitch, first PCM word */
   audio_poll();
   send32(0x34445141);send32(R32(SOUND_REG+36));
   send32(R32(SOUND_REG+40));send32(R32(SOUND_REG+24));
   send32(R32(SOUND_RAM));
   continue;
  }
  if(magic==0x34504143){ /* CAP4: return-to-loader capability */
   reply(0x34504143,1,frames);
   continue;
  }
  if(magic==0x34544552){ /* RET4: stop audio and return to resident dcload */
   audio_running=0;
   if(sound_initialized){R32(SOUND_REG+0)=0x8000;fifo_wait();}
   reply(0x344f5452,1,frames); /* RTO4 */
   while(!(FSR&0x40)); /* Drain the final UART byte before loader resets SCIF. */
   return; /* dcload go.s set PR to its resident entry at 0x8c004000. */
  }
  if(magic!=0x34494452)continue; /* RDI4 */
  mode=receive32();n=receive32();expected=receive32();
  flags=overruns=0;
  if(n>sizeof(payload)){send32(0x4c494146);continue;}
  for(u32 i=0;i<n;i++)payload[i]=receive();
render_frame:
  const u8 *source=payload;u32 source_len=n;int ok=1;
  if(mode==2 || mode==3){
   source_len=lz4_decode(payload,n,decoded,sizeof(decoded));
   if(!source_len)ok=0;
   source=decoded;mode-=2;
  }
  if(ok && mode==0 && source_len==19200){for(u32 i=0;i<19200;i++)stage[i]=source[i];for(u32 i=0;i<38;i++)mask[i]=255;}
  else if(ok && mode==1 && valid && source_len>=38){
   for(u32 i=0;i<19200;i++)stage[i]=current[i];
   for(u32 i=0;i<38;i++)mask[i]=source[i];
   u32 off=38;
   for(u32 t=0;t<300;t++)if(mask[t>>3]&(1u<<(t&7))){
    if(off+64>source_len){ok=0;break;}
    u32 x=(t%20)*8,y=(t/20)*8;
    for(u32 dy=0;dy<8;dy++)for(u32 dx=0;dx<8;dx++)stage[(y+dy)*160+x+dx]=source[off++];
   }
   if(off!=source_len)ok=0;
  }else ok=0;
  u32 crc=crc_data(stage,19200);
  if(ok && crc==expected && !flags && !overruns){
   u8 *tmp=current;current=stage;stage=tmp;valid=1;
   for(u32 t=0;t<300;t++)if(mask[t>>3]&(1u<<(t&7)))draw_tile(t);
   frames++;send32(0x454e4f44);
  }else send32(0x4c494146);
  send32(crc);send32(frames);send32(flags);send32(overruns);
  if(sync_mode){drain_uart();SCR=0;PORT=PORT_IDLE;audio_poll();}
 }
}
