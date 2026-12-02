#include "Arduino.h"
#include "string.h"
#include "stdio.h"

// Tiny fixed buffers capture exactly the bytes sent to each display.
extern "C" {
struct FILE;
FILE* fopen(const char*, const char*);
int fclose(FILE*);
size_t fwrite(const void*, size_t, size_t, FILE*);
int fprintf(FILE*, const char*, ...);
int printf(const char*, ...);
void exit(int);
void hostCreate(int);void hostTick(int);void hostLock(int);void hostOpener(int);
void hostRing(int);void hostTest();void hostReload();int hostSda();int hostScl();
}
struct Panel {
    uint8_t pixels[512]={};
    uint8_t pending[128]={};
    int count=0,offset=0,frames=0,bytes=0,begins=0,ends=0,invalidRestart=0;
    bool active=false,flippedX=false,flippedY=false;
    unsigned clock=0;
} panels[2];
int pins[4]={8,9,10,11};
int configuredClock=1000000;
int faultBus=-1, faultCount=0;
int simulatedTransactionMs=0;
extern int64_t hostNow;
int now=1000;
int checks=0;
FILE* raw;
FILE* indexFile;
int frameIndex=0;
void check(bool ok,const char* message){++checks;if(!ok){printf("FAIL: %s\n",message);exit(1);}}
int memdiff(const void* a,const void* b,size_t n){auto aa=static_cast<const uint8_t*>(a),bb=static_cast<const uint8_t*>(b);for(size_t i=0;i<n;++i)if(aa[i]!=bb[i])return 1;return 0;}
extern "C" int hostPreference(const char* key,int fallback){
    if(strstr(key,"enabled"))return 1;
    if(strcmp(key,"ssd1306hz")==0)return configuredClock;
    if(strstr(key,"address"))return 0x3c;
    bool second=strstr(key,"second")!=nullptr;
    if(strstr(key,"sda"))return pins[second?2:0];
    if(strstr(key,"scl"))return pins[second?3:1];
    return fallback;
}
extern "C" int hostWireBegin(int bus,int,int){auto& p=panels[bus];if(p.active)++p.invalidRestart;p.active=true;++p.begins;return 1;}
extern "C" void hostWireEnd(int bus){panels[bus].active=false;++panels[bus].ends;}
extern "C" void hostWireClock(int bus,unsigned hz){panels[bus].clock=hz;}
extern "C" void hostWireStart(int bus,int){panels[bus].count=0;}
extern "C" void hostWireWrite(int bus,int b){auto& p=panels[bus];check(p.count<128,"I2C transmission overflow");p.pending[p.count++]=b;}
extern "C" int hostWireFinish(int bus){auto& p=panels[bus];p.bytes+=p.count+1;
    hostNow+=simulatedTransactionMs;
    if(bus==faultBus&&faultCount>0){--faultCount;return 4;}
    if(p.pending[0]==0x40&&p.count){for(int i=1;i<p.count;++i)p.pixels[p.offset++%512]=p.pending[i];if(p.offset==512)++p.frames;}
    else if(p.pending[0]==0&&p.count>1){
        for(int i=1;i<p.count;++i){
            uint8_t command=p.pending[i];
            if(command==0x21){p.offset=0;i+=2;}
            else if(command==0x22)i+=2;
            else if(command==0xa0)p.flippedX=true;
            else if(command==0xc0)p.flippedY=true;
            else if(command==0x81||command==0x8d||command==0xa8||command==0xd3||command==0xd5||command==0xd9||command==0xda||command==0xdb||command==0x20)++i;
        }
    }
    return 0;
}
void tick(int t){now=t;hostTick(t);}
void start(int t=1000){hostCreate(t);now=t;hostLock(0);hostOpener(0);tick(t+16000);}
void snapshot(uint8_t* data){for(int b=0;b<2;++b)memcpy(data+b*512,panels[b].pixels,512);}
void capture(const char* scene,int elapsed){
    for(auto& p:panels)fwrite(p.pixels,1,512,raw);
    fprintf(indexFile,"%s{\"scene\":\"%s\",\"time\":%d}",frameIndex++?",":"",scene,elapsed);
}
int main(){
    raw=fopen("frames.raw","wb");indexFile=fopen("frames-index.json","wb");check(raw&&indexFile,"Cannot create frame output");fprintf(indexFile,"[");
    const char* names[]={"idle","ring","lock","unlock","unlatch","RTO","CM"};
    const int durations[]={4000,15000,9000,9000,9000,12000,12000};
    for(int scene=0;scene<7;++scene){
        start();
        if(scene==1)hostRing(1);
        if(scene==2){hostLock(1);tick(now+16000);hostLock(2);}
        if(scene==3)hostLock(3);
        if(scene==4)hostLock(4);
        if(scene==5)hostOpener(1);
        if(scene==6)hostOpener(2);
        int began=now;uint8_t first[1024];int differences[2]={};int bytesBefore=panels[0].bytes+panels[1].bytes;
        for(int t=0;t<=durations[scene];t+=40){
            tick(began+t);if(!t)snapshot(first);
            for(int bus=0;bus<2;++bus){
                int lit=0;for(auto byte:panels[bus].pixels)for(int bit=0;bit<8;++bit)lit+=(byte>>bit)&1;
                check(lit>15,"Display became blank during animation");
                differences[bus]+=memdiff(first+bus*512,panels[bus].pixels,512);
            }
            capture(names[scene],t);
        }
        check(differences[0]>0&&differences[1]>0,"Scene does not animate on both panels");
        printf("%s: changed samples %d / %d; average I2C bytes %.1f\n",names[scene],differences[0],differences[1],double(panels[0].bytes+panels[1].bytes-bytesBefore)/(durations[scene]/40+1));
    }
    start();tick(now+100);int before[2]={panels[0].frames,panels[1].frames};tick(now);tick(now+1);
    check(panels[0].frames==before[0]&&panels[1].frames==before[1],"Duplicate/sub-frame update bypassed cadence");
    for(auto& p:panels)check(p.flippedX&&p.flippedY,"180 degree orientation not configured");
    int ends=panels[0].ends;pins[0]=12;pins[1]=13;hostReload();
    check(panels[0].ends>ends&&panels[0].invalidRestart==0,"Old I2C bus was not ended before pin change");
    check(hostSda()==12&&hostScl()==13,"Reconfigured pins not reported");
    configuredClock=400000;hostReload();check(panels[0].clock==400000&&panels[1].clock==400000,"400 kHz I2C fallback did not apply");configuredClock=1000000;
    start();uint8_t original[1024];tick(now+80);snapshot(original);start();hostTest();tick(now+80);
    for(int bus=0;bus<2;++bus)check(memdiff(original+bus*512,panels[bus].pixels,512),"test() message not rendered on both panels");capture("test",80);
    hostCreate(0);now=0;hostLock(0);hostOpener(0);tick(1200);snapshot(original);
    hostCreate(0);now=0;hostLock(0);hostOpener(0);hostRing(1);tick(1200);
    for(int bus=0;bus<2;++bus)check(memdiff(original+bus*512,panels[bus].pixels,512),"Event at zero timestamp is not animated");
    hostCreate(1000);hostLock(0);hostOpener(0);tick(17000);snapshot(original);
    for(int offline=0;offline<2;++offline){
        hostCreate(1000);hostLock(offline==1?8:0);hostOpener(offline==0?7:0);tick(17000);
        for(int bus=0;bus<2;++bus)check(memdiff(original+bus*512,panels[bus].pixels,512)==(bus==offline),"OFFLINE must change only its own panel");
        hostLock(0);hostOpener(0);tick(137000);
        // Same wave/drift phase, well past the recovery transition.
        for(int bus=0;bus<2;++bus)check(!memdiff(original+bus*512,panels[bus].pixels,512),"Recovered panel did not restore its last confirmed state");
    }
    start();faultBus=0;faultCount=1;tick(now+40);
    check(panels[0].clock==400000&&panels[1].clock==400000,"I2C error did not fall back to 400kHz");
    int failedFrames=panels[0].frames,healthyFrames=panels[1].frames;
    tick(now+100);check(panels[0].frames==failedFrames,"Failed bus retried before backoff");
    check(panels[1].frames>healthyFrames,"Healthy display stopped during other bus failure");
    tick(now+5000);check(panels[0].frames>failedFrames,"Failed display did not recover after retry interval");
    start();simulatedTransactionMs=2;tick(now+40);simulatedTransactionMs=0;
    int slowFrames=panels[0].frames;tick(now+20);
    check(panels[0].frames==slowFrames,"Cadence ignored measured 36ms render/flush cost");
    tick(now+20);check(panels[0].frames>slowFrames,"Adaptive cadence did not resume after frame interval");
    fprintf(indexFile,"]");fclose(raw);fclose(indexFile);
    printf("PASS: %d checks; %d actual dual-panel frames captured.\n",checks,frameIndex);
    return 0;
}
