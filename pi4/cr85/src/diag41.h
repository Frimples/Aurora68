/* MPL-2.0. Single writers publish telemetry independent of the UI. */
#ifndef CR41_H
#define CR41_H
struct read44 {unsigned request,done,result,samples,reads,addr,elapsed;};
/* MPL-2.0. CR70. One completed-group snapshot per scheduling mode. */
#define SUM70(X) X(groups) X(failed) X(verified) X(wallUs) X(regOps) X(regUs) X(drqMiss) X(drqUs) X(readUs) X(writeUs) X(verifyUs) X(readBytes) X(writeBytes) X(verifyBytes) X(slices) X(gaps) X(gapUs) X(adbUs) X(crtUs) X(audioUs) X(candidates) X(extra) X(over240) X(releases) X(releaseUs) X(slow)
#define MAX70(X) X(maxGap) X(maxSlice) X(maxPoll) X(maxRelease)
#define TAIL70(X) X(target) X(lba) X(sectors) X(dataStatus) X(statusMsg) X(msgAck) X(ackFree) X(pollGap) X(polls) X(outcome)
#define ALL70(X) SUM70(X) MAX70(X) TAIL70(X)
#define ITEM70(k) unsigned k;
struct bank70 {ALL70(ITEM70)};
#undef ITEM70

struct trace77 {
 unsigned batches81,extra81,cut81;
 unsigned groups82,fields82,checks82,errors82,window82;
 unsigned armUs,maxArmUs,budgetUs,lateA1,noRoom,finalFault;
 unsigned noMark,partial,stopAt,stopHs,stopErr,stopUs,wrongMark,markByte,markUs,peakUs,fieldUs,pairs;
 unsigned eTicket,eState,eResult,pulses,removed,eFail,holdUs,acq,fifo,signal,lastErr,shortField,idCrc,dataCrc,hwCrc;
 unsigned hd,enters,mfmRead,crcBad,drive,density,skips,tags,seq,chunk,phase,sector,side,track,progress;
 unsigned cancelled,lock,first,failedLba,failedPhase,failedTrack,failedSide,failedSector,failedEpoch;
 unsigned flush,eject,unsafe,busy,timeout,watch,watchPc,watchOp,watchBus,watchSvc,watchLba,watchReq,watchDone,watchPhase;
};
struct stats41 {
 unsigned pi,ethcmd,noattach,quiet;
 unsigned active,keyboard,mouse,drops,claimed,online,errors,commands,blocks,cc;
 unsigned eth,link,speed,rx,tx,loss,disabled,bt,btchanges,btfail,btphase,btstart,btuart,btfw,btretry;
 unsigned usbCapacity,versionRetries;
 struct read44 ro[2];
 unsigned drive,disk,sense,mixed,csbs,bas,mode44,anyBus,anyStatus,nonidle;
 unsigned scanReq,scanDone,scanStop,scanState,scanUs,scanId,scanOp,scanLast,scanResult;
 unsigned selected,identified,sized,scanReads,scanWrites;
 struct {unsigned type,inqStatus,capStatus,lastLba,blockSize,text[28];} target[7];
 unsigned fdReq,fdDone,fdStop,readReq;
 struct {unsigned result,us,reads,nibs,motor,mode,marks,headers,attempts,bad,track,side,sector,format,signature,crc;} fd;
 struct {unsigned status,bytes,blocks,first,map,lba,valid,signature,crc,start,length;} vol[7];
 struct {unsigned ready[2],spin,first,polls,ff,z,high,min,max,gap,windows,raw[64],dt[64],n,slow48,within48;} iw;
 struct {unsigned mount,active,unit,start,length,fail,used,reads,denied,errors,last,us,peak;
         unsigned req,done,status,lba; unsigned char data[512];} sc;
 struct { unsigned managed,control,enable,rescan,blocked;
    unsigned desired,attached,ejected,epoch,sides,present,position,job,jobGen;
    unsigned group51, offered51, sense51, saved51, senseUs51, phaseSaved51;
    unsigned char more51[63][512];
    unsigned ping50,ack50,frames50,live50,audible50,audiodrop50,late50,ahead50,bc50,scHit50,scFill50,scCmd50,scPhase50,fdExtra50,hold50;
    unsigned hits,miss,retries,steps,changes,errors,denied,failed,scans,ready,readCount[8];
 } st;
 /* Set by the owning core before publication. sc.req/done also own the write payload. */
 unsigned scOpen61,usbVerified61,mask61,op61,usb61,usbWrites61,usbSync61,verified61[8],protect61,under61,failed61,scBatch61;
 unsigned policy72,through72,wrote72,skips72;
 unsigned stream73,stream67,bursts67[2],us67[2],errors67,fault67,peak67;
 unsigned bytes66[2],jobs66[2],bad66,bsr66,step66,offset66,wait66;
 unsigned mode70,wanted70,inflight70,changes70,seq70;
 struct bank70 bank70[2];
 struct trace77 f77;
 unsigned floppy[2],scsi[2],iwm[2],ncr[2],last[2];
 unsigned priority83,yield83,gaps83,sum83,max83,over83;
 unsigned scans84,late84,readyMax84,post84,pending84,seen84;
};
extern struct stats41 d41;
#define W41(f,x) __atomic_store_n(&d41.f,(unsigned)(x),__ATOMIC_RELAXED)
#define R41(f) __atomic_load_n(&d41.f,__ATOMIC_RELAXED)
#define I41(f) W41(f,R41(f)+1)
int attach41(unsigned slot,unsigned packet,unsigned vid,unsigned pid);
void detach41(unsigned slot);
int bulk41(unsigned slot,int in,unsigned char *buf,unsigned len,unsigned ms);
static inline void wire41(unsigned addr,int read){
 if(!R41(pi)||R41(quiet))return;
 if(addr>=0xc00000 && addr<0xe00000){I41(iwm[!read]);W41(last[0],addr);}
 if(addr>=0x580000 && addr<0x600000){I41(ncr[!read]);W41(last[1],addr);}
}
#endif
