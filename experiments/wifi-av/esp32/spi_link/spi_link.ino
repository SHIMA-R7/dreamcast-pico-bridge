#include <Arduino.h>
#include <driver/spi_master.h>
#include <driver/gpio.h>
#include <WiFi.h>
#include <Preferences.h>
#include <string.h>
#include <esp_rom_crc.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <errno.h>
#include <lwip/udp.h>
#include <lwip/tcpip.h>
#include <lwip/timeouts.h>
DMA_ATTR static uint8_t tx[16384] __attribute__((aligned(4))),rx[16384] __attribute__((aligned(4)));
static spi_device_handle_t dev=nullptr;static bool bus=false;
static WiFiServer networkServer(3337);
static String line;static uint32_t txseq=0;static bool active=false;
static uint32_t crcTable[256];
static void crcInit(){for(uint32_t i=0;i<256;i++){uint32_t c=i;for(int j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320u);crcTable[i]=c;}}
static uint32_t crc32(const uint8_t *p,size_t n){return esp_rom_crc32_le(0,p,n); }
static void put32(uint8_t *p,uint32_t v){memcpy(p,&v,4);}
static uint32_t get32(const uint8_t *p){uint32_t v;memcpy(&v,p,4);return v;}
static void makeFrame(uint8_t *p,uint32_t seq,uint32_t errors,uint8_t seed){put32(p,0x314b4e4c);put32(p+4,seq);put32(p+8,errors);put32(p+12,0);size_t i=16;for(;i+8<=16380;i+=8){uint8_t v=(uint8_t)(i*17+(i>>3)+seq*13+seed);p[i+0]=(uint8_t)(v+0);p[i+1]=(uint8_t)(v+17);p[i+2]=(uint8_t)(v+34);p[i+3]=(uint8_t)(v+51);p[i+4]=(uint8_t)(v+68);p[i+5]=(uint8_t)(v+85);p[i+6]=(uint8_t)(v+102);p[i+7]=(uint8_t)(v+119);}for(;i<16380;i++)p[i]=(uint8_t)(i*17+(i>>3)+seq*13+seed);put32(p+16380,crc32(p,16380));}
static bool checkFrame(const uint8_t *p,uint8_t seed){if(get32(p)!=0x314b4e4c || get32(p+16380)!=crc32(p,16380))return false;uint32_t seq=get32(p+4);size_t i=16;for(;i+8<=16380;i+=8){uint8_t v=(uint8_t)(i*17+(i>>3)+seq*13+seed);if(p[i+0]!=(uint8_t)(v+0))return false;if(p[i+1]!=(uint8_t)(v+17))return false;if(p[i+2]!=(uint8_t)(v+34))return false;if(p[i+3]!=(uint8_t)(v+51))return false;if(p[i+4]!=(uint8_t)(v+68))return false;if(p[i+5]!=(uint8_t)(v+85))return false;if(p[i+6]!=(uint8_t)(v+102))return false;if(p[i+7]!=(uint8_t)(v+119))return false;}for(;i<16380;i++)if(p[i]!=(uint8_t)(i*17+(i>>3)+seq*13+seed))return false;return true;}

static void reply(String s){Serial.print("DCR ");Serial.println(s);}
static void releasePins(){digitalWrite(27,HIGH);pinMode(27,OUTPUT);if(dev){spi_bus_remove_device(dev);dev=nullptr;}if(bus){spi_bus_free(SPI3_HOST);bus=false;}active=false;digitalWrite(27,HIGH);pinMode(27,OUTPUT);digitalWrite(18,LOW);pinMode(18,OUTPUT);digitalWrite(23,LOW);pinMode(23,OUTPUT);pinMode(19,INPUT);pinMode(25,INPUT_PULLDOWN);}
static bool ready(bool level,uint32_t limit=500){uint32_t t=millis();while(digitalRead(25)!=level){if(millis()-t>limit)return false;delayMicroseconds(5);}return true;}
static void command(String s){
 if(s=="WIFIDIAG"){wifi_ap_record_t ap={};esp_wifi_sta_get_ap_info(&ap);wifi_bandwidth_t bw;esp_wifi_get_bandwidth(WIFI_IF_STA,&bw);reply(String("{\"rssi\":")+ap.rssi+",\"channel\":"+ap.primary+",\"secondary\":"+(int)ap.second+",\"configured_bandwidth\":"+(int)bw+",\"heap\":"+ESP.getFreeHeap()+"}");return;}

 if(s=="HELLO" || s=="STATUS"){reply(String("{\"firmware\":\"pico-dc-wifi-bridge\",\"mac\":\"")+WiFi.macAddress()+"\",\"spi\":"+(active?"true":"false")+",\"uart\":false,\"wifi\":"+(WiFi.status()==WL_CONNECTED?"true":"false")+",\"ip\":\""+WiFi.localIP().toString()+"\"}");}
 else if(s=="WIFISAVED"){Preferences p;p.begin("dc_remote",true);String ssid=p.getString("ssid","");WiFi.disconnect(false,false);WiFi.begin(ssid.c_str(),p.getString("password","").c_str());p.end();reply("OK connecting");}
 else if(s=="STOP"){releasePins();reply("OK");}
 else if(s.startsWith("SPITEST ")){
  unsigned hz,n;if(sscanf(s.c_str()+8,"%u %u",&hz,&n)!=2 || !n || n>16384 || hz<100000 || hz>27000000){reply("ERROR arguments");return;}
  if(!bus){pinMode(25,INPUT_PULLDOWN);digitalWrite(27,HIGH);pinMode(27,OUTPUT);spi_bus_config_t bc={};bc.mosi_io_num=23;bc.miso_io_num=19;bc.sclk_io_num=18;bc.quadwp_io_num=-1;bc.quadhd_io_num=-1;bc.max_transfer_sz=16384;
    esp_err_t e=spi_bus_initialize(SPI3_HOST,&bc,SPI_DMA_CH_AUTO);if(e!=ESP_OK){reply("ERROR bus init "+String(e));return;}bus=true;}
  if(dev){spi_bus_remove_device(dev);dev=nullptr;}
  spi_device_interface_config_t dc={};dc.clock_speed_hz=hz;dc.mode=1;dc.spics_io_num=-1;dc.queue_size=1;dc.input_delay_ns=5;
  esp_err_t e=spi_bus_add_device(SPI3_HOST,&dc,&dev);if(e!=ESP_OK){reply("ERROR device init "+String(e));return;}active=true;int actual=0;spi_device_get_actual_freq(dev,&actual);
  uint32_t good=0,bad=0,remote=0,lastseq=0;bool continuity=true;String error="";uint64_t start=esp_timer_get_time(),gen_us=0,dma_us=0,verify_us=0,t0=0;

  for(unsigned i=0;i<n;i++){
   t0=esp_timer_get_time();makeFrame(tx,txseq++,0,0x53);gen_us+=esp_timer_get_time()-t0;
   if(!ready(true)){error="READY_HIGH timeout";break;}
   spi_transaction_t tr={};tr.length=16384*8;tr.tx_buffer=tx;tr.rx_buffer=rx;digitalWrite(27,LOW);t0=esp_timer_get_time();esp_err_t te=spi_device_polling_transmit(dev,&tr);dma_us+=esp_timer_get_time()-t0;
   bool low=ready(false);digitalWrite(27,HIGH);if(te!=ESP_OK || !low){error="DMA transfer or READY_LOW timeout";break;}
   t0=esp_timer_get_time();uint32_t seq=get32(rx+4);if(i && seq!=lastseq+1)continuity=false;lastseq=seq;remote=get32(rx+8);
   if(checkFrame(rx,0xa7))good++;else {bad++;error="frame mismatch";break;}verify_us+=esp_timer_get_time()-t0;
  }
  uint64_t us=esp_timer_get_time()-start;
  reply(String("{\"generate_us\":")+String((unsigned long long)gen_us)+",\"dma_us\":"+String((unsigned long long)dma_us)+",\"verify_us\":"+String((unsigned long long)verify_us)+",\"actual_khz\":"+actual+",\"hz\":"+hz+",\"requested_frames\":"+n+",\"good_frames\":"+good+",\"bad_frames\":"+bad+",\"remote_errors\":"+remote+",\"sequence_ok\":"+(continuity?"true":"false")+",\"microseconds\":"+String((unsigned long long)us)+",\"bytes_each_direction\":"+good*16384+",\"error\":\""+error+"\"}");
 } else reply("ERROR command");
}
static bool configureNetworkSpi(){
 if(!bus){pinMode(25,INPUT_PULLDOWN);digitalWrite(27,HIGH);pinMode(27,OUTPUT);spi_bus_config_t bc={};bc.mosi_io_num=23;bc.miso_io_num=19;bc.sclk_io_num=18;bc.quadwp_io_num=-1;bc.quadhd_io_num=-1;bc.max_transfer_sz=16384;
  if(spi_bus_initialize(SPI3_HOST,&bc,SPI_DMA_CH_AUTO)!=ESP_OK)return false;bus=true;}
 if(dev){spi_bus_remove_device(dev);dev=nullptr;}
 spi_device_interface_config_t dc={};dc.clock_speed_hz=27000000;dc.mode=1;dc.spics_io_num=-1;dc.queue_size=1;dc.input_delay_ns=5;
 if(spi_bus_add_device(SPI3_HOST,&dc,&dev)!=ESP_OK)return false;active=true;return true;
}
static bool exchangeNetworkFrame(){
 if(!ready(true))return false;
 spi_transaction_t tr={};tr.length=16384*8;tr.tx_buffer=tx;tr.rx_buffer=rx;
 digitalWrite(27,LOW);esp_err_t e=spi_device_polling_transmit(dev,&tr);bool low=ready(false);digitalWrite(27,HIGH);
 return e==ESP_OK && low && checkFrame(rx,0xa7) && get32(rx+8)==0;
}
struct FastJob {int fd;uint32_t count;volatile bool stop,done;volatile int error;QueueHandle_t freeq,readyq;uint8_t *slot[3];};
static FastJob fj;
static bool socketReadExact(int fd,uint8_t *p,size_t n){
 size_t got=0;while(got<n){int v=recv(fd,p+got,n-got,0);if(v>0){got+=v;continue;}if(v==0)return false;
 if(errno==EINTR)continue;if(errno!=EAGAIN && errno!=EWOULDBLOCK)return false;
 fd_set f;FD_ZERO(&f);FD_SET(fd,&f);timeval tv={10,0};if(select(fd+1,&f,nullptr,nullptr,&tv)<=0)return false;}
 return true;
}
static void networkReader(void*){
 for(uint32_t i=0;i<fj.count && !fj.stop;i++){
  int slot;if(xQueueReceive(fj.freeq,&slot,pdMS_TO_TICKS(10000))!=pdTRUE){fj.error=1;break;}
  if(!socketReadExact(fj.fd,fj.slot[slot],16384)){fj.error=2;break;}
  while(!fj.stop && xQueueSend(fj.readyq,&slot,pdMS_TO_TICKS(100))!=pdTRUE){}
 }
 __sync_synchronize();fj.done=true;vTaskDelete(nullptr);
}
static void fastUpload(WiFiClient &c,uint32_t n,uint32_t nonce,bool wifiOnly){
 if(!n || n>4096 || (!wifiOnly && !configureNetworkSpi())){c.stop();return;}
 memset(&fj,0,sizeof(fj));fj.fd=c.fd();fj.count=n;fj.freeq=xQueueCreate(3,sizeof(int));fj.readyq=xQueueCreate(3,sizeof(int));
 bool allocated=fj.freeq && fj.readyq;
 for(int i=0;i<3;i++){fj.slot[i]=(uint8_t*)heap_caps_malloc(16384,MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL);if(!fj.slot[i])allocated=false;}
 if(!allocated){for(int i=0;i<3;i++)free(fj.slot[i]);if(fj.freeq)vQueueDelete(fj.freeq);if(fj.readyq)vQueueDelete(fj.readyq);c.stop();releasePins();return;}
 for(int i=0;i<3;i++)xQueueSend(fj.freeq,&i,0);
 timeval tv={10,0};setsockopt(fj.fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
 c.write((const uint8_t*)"OKAY",4);
 if(xTaskCreatePinnedToCore(networkReader,"wifi-rx",4096,nullptr,2,nullptr,0)!=pdPASS){fj.done=true;fj.error=3;}
 uint64_t start=esp_timer_get_time();uint32_t good=0,last=0,upcrc=0,downcrc=0;bool ok=true;String error="";
 for(uint32_t i=0;i<n;i++){
  int slot=-1;while(xQueueReceive(fj.readyq,&slot,pdMS_TO_TICKS(100))!=pdTRUE){if(fj.done){error="network producer ended";ok=false;break;}}
  if(!ok)break;uint8_t *data=fj.slot[slot];
  if(!checkFrame(data,0x53)||get32(data+4)!=nonce+i){error="PC frame mismatch";ok=false;break;}
  upcrc=esp_rom_crc32_le(upcrc,data+16380,4);
  if(!wifiOnly){
   if(!ready(true)){error="READY HIGH";ok=false;break;}spi_transaction_t tr={};tr.length=16384*8;tr.tx_buffer=data;tr.rx_buffer=rx;
   digitalWrite(27,LOW);esp_err_t e=spi_device_polling_transmit(dev,&tr);bool low=ready(false);digitalWrite(27,HIGH);
   if(e!=ESP_OK || !low || !checkFrame(rx,0xa7)||get32(rx+8)){error="SPI mismatch or remote error";ok=false;break;}
   uint32_t seq=get32(rx+4);if(i && seq!=last+1){error="Pico sequence";ok=false;break;}last=seq;downcrc=esp_rom_crc32_le(downcrc,rx+16380,4);
  }
  good++;xQueueSend(fj.freeq,&slot,0);
 }
 uint64_t transfer=esp_timer_get_time()-start;
 fj.stop=true;if(!ok)shutdown(fj.fd,SHUT_RD);while(!fj.done)delay(1);
 if(fj.error){ok=false;error="network producer error "+String(fj.error);}
 if(ok && !wifiOnly)for(int i=0;i<2;i++){makeFrame(tx,txseq++,0,0x53);if(!exchangeNetworkFrame()){ok=false;error="final Pico validation";break;}}
 uint64_t verified=esp_timer_get_time()-start;
 for(int i=0;i<3;i++)free(fj.slot[i]);vQueueDelete(fj.freeq);vQueueDelete(fj.readyq);
 c.printf("{\"complete\":%s,\"frames\":%u,\"payload_bytes\":%u,\"up_frame_crc32\":\"%08x\",\"down_frame_crc32\":\"%08x\",\"transfer_us\":%llu,\"verified_us\":%llu,\"pico_errors\":%u,\"wifi_only\":%s,\"error\":\"%s\"}\n",ok?"true":"false",good,good*16364,upcrc,downcrc,(unsigned long long)transfer,(unsigned long long)verified,wifiOnly?0:get32(rx+8),wifiOnly?"true":"false",error.c_str());
 c.flush();c.stop();releasePins();
}
struct UdpJob{struct udp_pcb *pcb;ip_addr_t allowedIp,peerAddr;uint16_t peerPort;uint32_t count,nonce;volatile bool stop,done,peerSet,started,ackRequested;volatile uint32_t base,ackSeq,packets,duplicates,lastAckBase;uint32_t id[4];uint16_t mask[4];bool readyFlag[4];uint8_t *slot[4];QueueHandle_t notify;};
static UdpJob uj;static portMUX_TYPE udpMux=portMUX_INITIALIZER_UNLOCKED;
static void udpAck(){
 if(!uj.peerSet || !uj.pcb)return;uint8_t ack[24];memcpy(ack,"ACK1",4);put32(ack+4,uj.nonce);
 portENTER_CRITICAL(&udpMux);uint32_t b=uj.base;put32(ack+8,++uj.ackSeq);put32(ack+12,b);
 for(int j=0;j<4;j++){uint32_t f=b+j;uint16_t m=f<uj.count && uj.id[f&3]==f?uj.mask[f&3]:0;memcpy(ack+16+2*j,&m,2);}portEXIT_CRITICAL(&udpMux);
 struct pbuf *p=pbuf_alloc(PBUF_TRANSPORT,24,PBUF_RAM);if(p){pbuf_take(p,ack,24);udp_sendto(uj.pcb,p,&uj.peerAddr,uj.peerPort);pbuf_free(p);}uj.lastAckBase=b;uj.ackRequested=false;
}
static void udpReceive(void*,struct udp_pcb*,struct pbuf *p,const ip_addr_t *addr,u16_t port){
 if(!p)return;if(uj.stop){pbuf_free(p);return;}uint8_t h[16];
 if(p->tot_len>=16 && pbuf_copy_partial(p,h,16,0)==16 && !memcmp(h,"UDS1",4) && get32(h+4)==uj.nonce && ip_addr_cmp(addr,&uj.allowedIp)){
  uint32_t frame=get32(h+8);uint16_t part,len;memcpy(&part,h+12,2);memcpy(&len,h+14,2);
  if(frame<uj.count && part<12 && len==(part==11?984:1400) && p->tot_len==16+len && (!uj.peerSet || port==uj.peerPort)){
   if(!uj.peerSet){ip_addr_copy(uj.peerAddr,*addr);uj.peerPort=port;uj.peerSet=true;}uj.packets++;uint slot=frame&3;bool write=false;
   portENTER_CRITICAL(&udpMux);if(uj.id[slot]==frame && frame>=uj.base && frame<uj.base+4 && !uj.readyFlag[slot]){write=!(uj.mask[slot]&(1u<<part));if(!write)uj.duplicates++;}portEXIT_CRITICAL(&udpMux);
   if(write && pbuf_copy_partial(p,uj.slot[slot]+part*1400,len,16)==len){bool complete=false;portENTER_CRITICAL(&udpMux);uj.mask[slot]|=1u<<part;if(uj.mask[slot]==0xfff){uj.readyFlag[slot]=true;complete=true;}portEXIT_CRITICAL(&udpMux);if(complete){int v=slot;xQueueSend(uj.notify,&v,0);}}
   if(uj.packets%8==0)udpAck();
  }
 }
 pbuf_free(p);
}
static void udpTimer(void*){
 if(uj.stop){if(uj.pcb){udp_remove(uj.pcb);uj.pcb=nullptr;}uj.done=true;return;}
 udpAck();sys_timeout(2,udpTimer,nullptr);
}
static void udpStart(void*){
 uj.pcb=udp_new_ip_type(IPADDR_TYPE_V4);if(!uj.pcb || udp_bind(uj.pcb,IP_ANY_TYPE,3338)!=ERR_OK){if(uj.pcb)udp_remove(uj.pcb);uj.pcb=nullptr;uj.done=true;uj.started=true;return;}
 udp_recv(uj.pcb,udpReceive,nullptr);sys_timeout(2,udpTimer,nullptr);uj.started=true;
}
static void udpUpload(WiFiClient &c,uint32_t n,uint32_t nonce){
 if(!n || n>4096 || !configureNetworkSpi()){c.stop();return;}
 memset(&uj,0,sizeof(uj));uj.count=n;uj.nonce=nonce;ipaddr_aton(c.remoteIP().toString().c_str(),&uj.allowedIp);uj.notify=xQueueCreate(4,sizeof(int));bool allocated=uj.notify;
 for(int i=0;i<4;i++){uj.id[i]=i;uj.slot[i]=(uint8_t*)heap_caps_malloc(16384,MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL);if(!uj.slot[i])allocated=false;}
 if(!allocated){for(int i=0;i<4;i++)free(uj.slot[i]);if(uj.notify)vQueueDelete(uj.notify);c.stop();releasePins();return;}
 if(tcpip_callback(udpStart,nullptr)!=ERR_OK){uj.started=true;uj.done=true;}while(!uj.started)delay(1);
 if(uj.done){for(int i=0;i<4;i++)free(uj.slot[i]);vQueueDelete(uj.notify);c.stop();releasePins();return;}
 c.write((const uint8_t*)"OKAY",4);
 uint64_t start=esp_timer_get_time();uint32_t good=0,last=0,upcrc=0,downcrc=0,retries=0;bool ok=true;String error="";
 for(uint32_t i=0;i<n;i++){
  uint slot=i&3;uint32_t waiting=millis();bool available=false;
  while(!uj.done){portENTER_CRITICAL(&udpMux);available=uj.id[slot]==i && uj.readyFlag[slot];portEXIT_CRITICAL(&udpMux);if(available)break;int notify;if(millis()-waiting>10000)break;xQueueReceive(uj.notify,&notify,pdMS_TO_TICKS(20));}
  if(!available){error="UDP frame timeout";ok=false;break;}
  uint8_t *data=uj.slot[slot];
  if(!checkFrame(data,0x53)||get32(data+4)!=nonce+i){
   if(get32(data)!=0x314b4e4c || get32(data+16380)!=crc32(data,16380)){
    retries++;if(retries>64){error="too many frame CRC retries";ok=false;break;}
    portENTER_CRITICAL(&udpMux);uj.mask[slot]=0;uj.readyFlag[slot]=false;portEXIT_CRITICAL(&udpMux);uj.ackRequested=true;i--;continue;
   }
   error="PC payload mismatch";ok=false;break;
  }
  upcrc=esp_rom_crc32_le(upcrc,data+16380,4);
  if(!ready(true)){error="READY HIGH";ok=false;break;}spi_transaction_t tr={};tr.length=16384*8;tr.tx_buffer=data;tr.rx_buffer=rx;
  digitalWrite(27,LOW);esp_err_t e=spi_device_polling_transmit(dev,&tr);bool low=ready(false);digitalWrite(27,HIGH);
  if(e!=ESP_OK || !low || !checkFrame(rx,0xa7)||get32(rx+8)){error="SPI CRC or Pico error";ok=false;break;}
  uint32_t seq=get32(rx+4);if(i && seq!=last+1){error="Pico sequence";ok=false;break;}last=seq;downcrc=esp_rom_crc32_le(downcrc,rx+16380,4);good++;
  portENTER_CRITICAL(&udpMux);uj.readyFlag[slot]=false;uj.mask[slot]=0;uj.id[slot]=i+4;uj.base=i+1;portEXIT_CRITICAL(&udpMux);uj.ackRequested=true;
 }
 uint64_t transfer=esp_timer_get_time()-start;uj.ackRequested=true;if(ok){uint32_t t=millis();while(uj.lastAckBase<n && !uj.done && millis()-t<100)delay(1);}uj.stop=true;while(!uj.done)delay(1);
 if(ok)for(int i=0;i<2;i++){makeFrame(tx,txseq++,0,0x53);if(!exchangeNetworkFrame()){ok=false;error="final Pico validation";break;}}
 uint64_t verified=esp_timer_get_time()-start;
 for(int i=0;i<4;i++)free(uj.slot[i]);vQueueDelete(uj.notify);
 c.printf("{\"complete\":%s,\"frames\":%u,\"payload_bytes\":%u,\"up_frame_crc32\":\"%08x\",\"down_frame_crc32\":\"%08x\",\"transfer_us\":%llu,\"verified_us\":%llu,\"pico_errors\":%u,\"udp_packets\":%u,\"duplicate_packets\":%u,\"frame_crc_retries\":%u,\"error\":\"%s\"}\n",ok?"true":"false",good,good*16364,upcrc,downcrc,(unsigned long long)transfer,(unsigned long long)verified,get32(rx+8),uj.packets,uj.duplicates,retries,error.c_str());
 c.flush();c.stop();releasePins();
}
static bool exchangeRpc(){
 if(!ready(true,3000))return false;spi_transaction_t tr={};tr.length=16384*8;tr.tx_buffer=tx;tr.rx_buffer=rx;
 digitalWrite(27,LOW);esp_err_t e=spi_device_polling_transmit(dev,&tr);bool low=ready(false);digitalWrite(27,HIGH);
 return e==ESP_OK && low && get32(rx)==0x314b4e4c && get32(rx+8)==0 && get32(rx+16380)==crc32(rx,16380);
}
static void networkRpc(WiFiClient &c,const uint8_t *initial){
 uint8_t h[20];memcpy(h,initial,12);if(c.readBytes(h+12,8)!=8){c.stop();return;}
 uint32_t op=get32(h+4),arg=get32(h+8),id=get32(h+12),len=get32(h+16);
 if(op<1 || op>7 || len>2048 || (op==2 && (arg!=len || arg>2048)) || (op==3 && (len!=4 || arg>4096)) || (op!=2 && op!=3 && len!=0)){c.stop();return;}
 memset(tx,0,16384);if(c.readBytes(tx+16,len)!=len){c.stop();return;}uint32_t check;if(c.readBytes((uint8_t*)&check,4)!=4){c.stop();return;}
 uint32_t crc=esp_rom_crc32_le(0,h,20);crc=esp_rom_crc32_le(crc,tx+16,len);if(crc!=check || !configureNetworkSpi()){c.stop();return;}
 put32(tx,0x314b4e4c);put32(tx+4,id);put32(tx+8,arg);put32(tx+12,op);put32(tx+16380,crc32(tx,16380));bool found=false;
 for(int poll=0;poll<4;poll++){
  if(!exchangeRpc())break;
  if(get32(rx+12)==(op|0x80000000) && get32(rx+16)==id){uint32_t n=get32(rx+24);if(n<=4096){uint8_t prefix[8];memcpy(prefix,"RSP1",4);put32(prefix+4,32+n);c.write(prefix,8);c.write(rx,28+n);c.write(rx+16380,4);found=true;}break;}
  makeFrame(tx,txseq++,0,0x53);
 }
 c.flush();c.stop();releasePins();
}
// Buffer and CRC-check the entire command before any UART write. No retry after
// partial delivery: the host must not duplicate bytes in the DC receive stream.
static void uartBulk(WiFiClient &c,const uint8_t *h,bool withReceipt=false){
 uint32_t n=get32(h+4),id=get32(h+8),expected=0,written=0,chunks=0;
 if(!n || n>65536){c.stop();return;}
 uint8_t *payload=(uint8_t*)malloc(n);
 if(!payload){c.stop();return;}
 uint64_t begin=esp_timer_get_time();
 bool good=c.readBytes((uint8_t*)&expected,4)==4 && c.readBytes(payload,n)==n;
 if(good)good=crc32(payload,n)==expected;
 uint32_t network_us=esp_timer_get_time()-begin;
 if(good)good=configureNetworkSpi();
 begin=esp_timer_get_time();
 const uint32_t block=16360;
 uint32_t total=(n+block-1)/block;
 // A Pico response arrives two SPI frames later. Send the next UART command
 // while receiving an earlier receipt, rather than polling with empty frames
 // between every 2 KiB. READY also waits for the Pico UART worker to finish.
 for(uint32_t frame=0;good && chunks<total && frame<total+4;frame++){
  if(frame<total){
   uint32_t off=frame*block,count=n-off;if(count>block)count=block;
   memset(tx,0,16384);put32(tx,0x314b4e4c);put32(tx+4,id+frame);
   put32(tx+8,count);put32(tx+12,2);memcpy(tx+16,payload+off,count);
   put32(tx+16380,crc32(tx,16380));
  }else makeFrame(tx,txseq++,0,0x53);
  if(!exchangeRpc()){good=false;break;}
  uint32_t reply=get32(rx+16);
  if(get32(rx+12)==0x80000002 && reply>=id && reply-id<total){
   uint32_t count=n-chunks*block;if(count>block)count=block;
   if(reply!=id+chunks || get32(rx+20)!=0 || get32(rx+24)!=4 || get32(rx+28)!=count){good=false;break;}
   written+=count;chunks++;
  }
 }
 good=good && chunks==total && written==n;
 uint8_t receipt[20];bool receiptReady=false;
 if(good && withReceipt){
  uint32_t request=id+total+10;
  memset(tx,0,16384);put32(tx,0x314b4e4c);put32(tx+4,request);
  put32(tx+8,20);put32(tx+12,3);put32(tx+16,1000);
  put32(tx+16380,crc32(tx,16380));
  for(int poll=0;poll<4;poll++){
   if(!exchangeRpc())break;
   if(get32(rx+12)==0x80000003 && get32(rx+16)==request){
    if(get32(rx+20)==0 && get32(rx+24)==20){memcpy(receipt,rx+28,20);receiptReady=true;}
    break;
   }
   makeFrame(tx,txseq++,0,0x53);
  }
  if(!receiptReady)good=false;
 }
 uint32_t spi_us=esp_timer_get_time()-begin;
 free(payload);
 uint8_t result[24];memcpy(result,good?"UBOK":"UBER",4);
 put32(result+4,written);put32(result+8,expected);put32(result+12,network_us);
 put32(result+16,spi_us);put32(result+20,chunks);c.write(result,sizeof(result));
 if(good && receiptReady)c.write(receipt,sizeof(receipt));
 c.flush();c.stop();releasePins();
}
static void networkBench(){
 WiFiClient c=networkServer.accept();if(!c)return;
 c.setNoDelay(true);c.setTimeout(10000);c.printf("DCRMAC %s\n",WiFi.macAddress().c_str());
 uint8_t h[12];if(c.readBytes(h,12)!=12){c.stop();return;}
 if(!memcmp(h,"UDP1",4)){udpUpload(c,get32(h+4),get32(h+8));return;}
 if(!memcmp(h,"UPP1",4)||!memcmp(h,"WUP1",4)){fastUpload(c,get32(h+4),get32(h+8),!memcmp(h,"WUP1",4));return;}
 if(!memcmp(h,"RPC1",4)){networkRpc(c,h);return;}
 if(!memcmp(h,"UBK1",4)){uartBulk(c,h);return;}
 if(!memcmp(h,"UBK2",4)){uartBulk(c,h,true);return;}
 bool upload=!memcmp(h,"UPL1",4)||!memcmp(h,"DUP1",4),download=!memcmp(h,"DNL1",4)||!memcmp(h,"DUP1",4);
 uint32_t n=get32(h+4),nonce=get32(h+8);
 if((!upload && !download)||!n||n>4096||!configureNetworkSpi()){c.stop();return;}
 c.write((const uint8_t*)"OKAY",4);
 uint32_t good=0,last=0,upcrc=0,downcrc=0;bool ok=true;String error="";uint64_t start=esp_timer_get_time();
 for(uint32_t i=0;i<n;i++){
  if(upload){
   if(c.readBytes(tx,16384)!=16384){error="network short read";ok=false;break;}
   if(!checkFrame(tx,0x53)||get32(tx+4)!=nonce+i){error="PC frame mismatch";ok=false;break;}
   upcrc=esp_rom_crc32_le(upcrc,tx+16,16364);
  }else makeFrame(tx,txseq++,0,0x53);
  if(!exchangeNetworkFrame()){error="SPI data, CRC, READY or Pico error";ok=false;break;}
  uint32_t seq=get32(rx+4);if(i && seq!=last+1){error="Pico sequence mismatch";ok=false;break;}last=seq;
  downcrc=esp_rom_crc32_le(downcrc,rx+16,16364);good++;
  if(download && c.write(rx,16384)!=16384){error="network short write";ok=false;break;}
 }
 uint64_t transfer_us=esp_timer_get_time()-start;
 if(ok)for(int i=0;i<2;i++){makeFrame(tx,txseq++,0,0x53);if(!exchangeNetworkFrame()){error="final Pico validation";ok=false;break;}}
 uint64_t verified_us=esp_timer_get_time()-start;
 c.printf("{\"complete\":%s,\"frames\":%u,\"payload_bytes\":%u,\"up_crc32\":\"%08x\",\"down_crc32\":\"%08x\",\"transfer_us\":%llu,\"verified_us\":%llu,\"pico_errors\":%u,\"error\":\"%s\"}\n",ok?"true":"false",good,good*16364,upcrc,downcrc,(unsigned long long)transfer_us,(unsigned long long)verified_us,get32(rx+8),error.c_str());
 c.flush();c.stop();releasePins();
}
void setup(){crcInit();for(int p:{18,19,21,23,25,27})pinMode(p,INPUT);Serial.begin(115200);WiFi.mode(WIFI_STA);WiFi.setSleep(false);esp_wifi_set_bandwidth(WIFI_IF_STA,WIFI_BW_HT40);Preferences prefs;prefs.begin("dc_remote",true);String ssid=prefs.getString("ssid","");if(ssid.length())WiFi.begin(ssid.c_str(),prefs.getString("password","").c_str());prefs.end();networkServer.begin();reply("READY pico-dc-wifi-bridge");}
void loop(){while(Serial.available()){char c=Serial.read();if(c=='\n'){command(line);line="";}else if(c!='\r'){if(line.length()<256)line+=c;else line="";}}if(WiFi.status()==WL_CONNECTED)networkBench();delay(1);}
