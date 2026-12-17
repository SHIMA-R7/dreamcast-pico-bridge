typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
#define R16(a) (*(volatile u16*)(a))
#define R8(a) (*(volatile u8*)(a))
#define PORT R16(0xffe80020)
static u8 storage[65556+16] __attribute__((aligned(32)));
static u8 scratch[2352] __attribute__((aligned(32)));
#define frame (storage+16)
extern int gd_req(int,void*), gd_stat(int,int*), gd_exec(void), gd_init(void), gd_type(int*), gd_drive(int*);
static int gd_error[4];
static int stage, init_attempts, drive[2], last_id;
static u32 controller_before,controller_after;
static void reactivate_drive(void) {
    volatile u32 *state=(volatile u32*)0xa05f74ec;
    volatile u32 *react=(volatile u32*)0xa05f74e4;
    volatile u32 *bios=(volatile u32*)0xa0000000;
    controller_before=*state;
    if(controller_before!=3) {
        u32 bytes=(*(volatile u16*)0xa0000000==0xe6ff) ? 1024 : 2097152;
        *react=bytes-1;
        for(u32 i=0;i<bytes/4;i++) (void)bios[i];
    }
    controller_after=*state;
}
static int command(int cmd,void *args) {
    int id=0;
    for(u32 request_tries=0;request_tries<100000;request_tries++) {
        id=gd_req(cmd,args); last_id=id;
        gd_exec();
        if(id>0) break;
    }
    if(id<=0) return -100;
    for(u32 tries=0;tries<1000000;tries++) {
        gd_exec(); int status=gd_stat(id,gd_error);
        if(status==2) return 0;
        if(status!=1) return -200-status;
    }
    return -300;
}
static void invalidate_payload(void) {
    for(u32 i=0;i<65536;i+=32) {
        void *addr=frame+16+i;
        __asm__ volatile("ocbi @%0"::"r"(addr):"memory");
    }
}

static u32 table[256];
static void crc_init(void) {
    for(u32 i=0;i<256;i++) {
        u32 c=i; for(int k=0;k<8;k++) c=(c>>1)^((0u-(c&1))&0xedb88320u);
        table[i]=c;
    }
}
static u32 crc32(const u8 *p,u32 n) {
    u32 c=~0u; for(u32 i=0;i<n;i++) c=table[(c^p[i])&255]^(c>>8); return ~c;
}
static void byte(u8 b) {
#define BIT(k) { u16 v=0x22|((b>>(k))&1); PORT=v; PORT=v|0x10; }
    BIT(7); BIT(6); BIT(5); BIT(4); BIT(3); BIT(2); BIT(1); BIT(0);
    PORT=0x22;
}
static u32 packet_seq;
static void clear_payload(void) { for(u32 i=0;i<65536;i++) frame[16+i]=0; }
static void emit(u32 magic,u32 block,u32 amount) {
    ((u32*)frame)[0]=magic; ((u32*)frame)[1]=packet_seq++;
    ((u32*)frame)[2]=block; ((u32*)frame)[3]=amount;
    ((u32*)(frame+65552))[0]=crc32(frame+16,65536);
    while(!(PORT&1));
    for(u32 i=0;i<65556;i++) byte(frame[i]);
    while(PORT&1);
}
typedef struct { u32 id,first,bytes,sector_size,chunk_bytes,sectors,type,nominal,session,gap; } Plan;
static Plan plans[200]; static u32 plan_count,track_count; static u32 toc[2][102];
static int report_error(int rc,u32 sector) {
    clear_payload(); ((int*)(frame+16))[0]=rc; ((u32*)(frame+16))[1]=sector;
    for(int i=0;i<4;i++) ((int*)(frame+16))[2+i]=gd_error[i];
    emit(0x31464344,sector,0); return rc;
}
static int format(u32 type) {
    int rc=-1;
    for(int i=0;i<8;i++) { rc=command(24,(void*)0); if(!rc) break; }
    if(rc) return rc;
    gd_drive(drive);
    int p[4]={0,type==4 ? 8192 : 4096,type==4 ? (drive[1]==32 ? 2048 : 1024) : 0,type==4 ? 2048 : 2352};
    return gd_type(p)<0 ? -400 : 0;
}
static void add_plan(u32 id,u32 start,u32 end,u32 type,u32 nominal,u32 area,u32 gap) {
    Plan *p=&plans[plan_count++];
    p->id=id; p->first=start; p->sectors=end-start; p->type=type;
    p->sector_size=type==4 ? 2048 : 2352; p->chunk_bytes=p->sector_size*(type==4 ? 32 : 27);
    p->bytes=p->sectors*p->sector_size; p->nominal=nominal; p->session=area; p->gap=gap;
}
static int make_plan(void) {
    plan_count=0; track_count=0;
    for(u32 area=0;area<2;area++) {
        int args[2]={area,(int)toc[area]};
        int rc=command(19,args); if(rc) return rc;
        u32 first=(toc[area][99]>>16)&255,last=(toc[area][100]>>16)&255;
        if(!first || last>99 || last<first) return -500;
        for(u32 t=first;t<=last;t++) {
            u32 entry=toc[area][t-1],start=entry&0xffffff;
            u32 next=t==last ? toc[area][101] : toc[area][t];
            u32 end=next&0xffffff,type=(entry>>28)&4;
            if(end<=start || plan_count>=198) return -501;
            u32 gap=(type==4 && t<last && !((next>>28)&4)) ? 150 : 0;
            if(end-start<=gap) return -502;
            add_plan(t,start,end-gap,type,start,area,0); track_count++;
            if(gap) add_plan(100+t+1,end-gap,end,0,end,area,1);
        }
    }
    /* Supplement every audio-to-data boundary twice, using its own TOC. */
    u32 normal_count=plan_count;
    for(u32 i=0;i<normal_count;i++) {
        Plan *p=&plans[i];
        if(p->gap || p->type!=0 || p->id>=100) continue;
        for(u32 j=0;j<normal_count;j++) {
            Plan *next=&plans[j];
            if(next->gap || next->id!=p->id+1 || next->session!=p->session || next->type!=4) continue;
            if(p->sectors<150 || plan_count+2>198) return -503;
            u32 end=p->first+p->sectors;
            add_plan(200+p->id,end-150,end,0,p->first,p->session,1);
            add_plan(300+p->id,end-150,end,0,p->first,p->session,1);
        }
    }
    clear_payload(); ((u32*)(frame+16))[0]=1; ((u32*)(frame+16))[1]=plan_count; ((u32*)(frame+16))[2]=track_count;
    for(u32 a=0;a<2;a++) for(u32 j=0;j<102;j++) ((u32*)(frame+16+16))[a*102+j]=toc[a][j];
    for(u32 i=0;i<plan_count;i++) for(u32 j=0;j<10;j++) ((u32*)(frame+16+832))[i*10+j]=((u32*)&plans[i])[j];
    emit(0x31544344,plan_count,track_count); return 0; /* DCT1 TOCs and plans */
}
static int stream(Plan *p) {
    int rc;
    if(p->id>=200) {
        Plan *warm=(Plan*)0;
        for(u32 j=0;j<plan_count;j++) if(plans[j].id<100 && plans[j].type==4 && plans[j].session==p->session) { warm=&plans[j]; break; }
        if(!warm) return report_error(-504,p->first);
        rc=format(4); if(rc) return report_error(rc,warm->first);
        u32 count=warm->sectors<32 ? warm->sectors : 32;
        int args[4]={warm->first,count,(int)((u32)(frame+16)|0x20000000u),0};
        rc=command(16,args); if(rc) return report_error(rc,warm->first);
        rc=format(0); if(rc) return report_error(rc,p->first);
        for(u32 fad=p->nominal;fad<p->first;fad++) {
            int one[4]={fad,1,(int)((u32)scratch|0x20000000u),0};
            rc=command(16,one); if(rc) return report_error(rc,fad);
        }
    } else { rc=format(p->type); if(rc) return report_error(rc,p->first); }
    clear_payload(); for(int j=0;j<10;j++) ((u32*)(frame+16))[j]=((u32*)p)[j];
    emit(0x31424344,0,p->bytes);
    u32 cumulative=~0u,done=0,block=0;
    while(done<p->sectors) {
        u32 count=p->type==4 ? 32 : 27;
        if(count>p->sectors-done) count=p->sectors-done;
        u32 length=count*p->sector_size;
        int args[4]={p->first+done,count,(int)((u32)(frame+16)|0x20000000u),0};
        if(p->id>=200) {
            for(u32 k=0;k<count;k++) {
                int one[4]={p->first+done+k,1,(int)((u32)(frame+16+k*2352)|0x20000000u),0};
                rc=command(16,one); if(rc) return report_error(rc,p->first+done+k);
            }
        } else { rc=command(16,args); if(rc) return report_error(rc,p->first+done); }
        invalidate_payload(); for(u32 i=length;i<65536;i++) frame[16+i]=0;
        u32 nonzero=0; for(u32 i=0;i<65536;i+=4) nonzero|=*(u32*)(frame+16+i);
        for(u32 i=0;i<length;i++) cumulative=table[(cumulative^frame[16+i])&255]^(cumulative>>8);
        if(nonzero) emit(0x315a4344,block,length);
        done+=count; block++;
    }
    clear_payload(); ((u32*)(frame+16))[0]=p->id; ((u32*)(frame+16))[1]=~cumulative;
    emit(0x31454344,block,p->bytes); return 0;
}
void c_start(void) {
    for(int i=0;i<4;i++) gd_error[i]=0;
    drive[0]=drive[1]=0; stage=0; init_attempts=0; last_id=0;
    crc_init();
    /* dcload left 57600 UART initialized. Wait for P before taking pins. */
    while(!(R16(0xffe80010)&2));
    u8 key=R8(0xffe80014); R16(0xffe80010)&=~2;
    if(key!='P') for(;;);
    /* First see READY low; Pico releases its CTS driver before lowering READY. */
    while(PORT&1);
    R16(0xffe80008)=0; R16(0xffe80018)=6; R16(0xffe80018)=0;
    /* CTS output clock, TXD output data, RTS disconnected. */
    PORT=0x22;
    reactivate_drive();
    gd_init(); stage=1;
    int rc=-1;
    for(init_attempts=0;init_attempts<8;init_attempts++) {
        rc=command(24,(void*)0);
        if(!rc) break;
    }
    if(!rc) { stage=2; gd_drive(drive); }
    int type[4]={0,8192,drive[1]==32 ? 2048 : 1024,2048};
    if(!rc && gd_type(type)<0) rc=-400;
    packet_seq=0;
    if(!rc) rc=make_plan();
    if(rc) report_error(rc,0);
    else for(u32 i=0;i<plan_count;i++) { rc=stream(&plans[i]); if(rc) break; }
    int stop_rc=command(33,(void*)0);
    if(!rc) {
        clear_payload(); ((int*)(frame+16))[0]=stop_rc;
        emit(0x31444344,plan_count,track_count); /* DCD1 all streams finished */
    }
    for(;;) __asm__ volatile("nop");
}
