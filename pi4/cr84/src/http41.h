/* Called only after existing source and token checks. No body data is executed. */
static int action41(const char *path){
 if(!R41(pi))return 0;
 if(!__builtin_strcmp(path,"/cr41/bt/start"))W41(btstart,1);
 else if(!__builtin_strcmp(path,"/cr41/trace/on"))W41(quiet,0);
 else if(!__builtin_strcmp(path,"/cr41/trace/off"))W41(quiet,1);
 else if(!__builtin_strcmp(path,"/cr41/usb/on"))W41(noattach,0);
 else if(!__builtin_strcmp(path,"/cr41/usb/off"))W41(noattach,1);
 else if(!__builtin_strcmp(path,"/cr41/eth/on"))W41(ethcmd,1);
 else if(!__builtin_strcmp(path,"/cr41/eth/off"))W41(ethcmd,2);
 else return 0;
 return 1;
}
static void json41(char *b){
 sprintf(b,"{\"kernel\":\"CR84\",\"trace\":%u,\"usb\":{\"controller\":%u,\"keyboards\":%u,\"mice\":%u,\"drops\":%u,"
 "\"allowNew\":%u,\"readOnly\":%s,\"devices\":%u,\"volumes\":%u,\"commands\":%u,\"blocksRead\":%u,\"errors\":%u,\"lastCC\":%u},"
 "\"genet\":{\"state\":%u,\"bootOff\":%u,\"pending\":%u,\"link\":%u,\"mbps\":%u,\"rx\":%u,\"tx\":%u,\"errors\":%u},"
 "\"bluetooth\":{\"state\":%u,\"transitions\":%u,\"failures\":%u,\"requested\":%u,\"phase\":%u,\"uart\":%u,\"fwBytes\":%u,\"retry\":%u,\"versionRetries\":%u},"
 "\"floppy\":{\"route\":\"guest-only\",\"guestRead\":%u,\"guestWrite\":%u,\"wireRead\":%u,\"wireWrite\":%u,\"lastWireAddr\":%u},"
 "\"scsi\":{\"route\":\"guest-only\",\"guestRead\":%u,\"guestWrite\":%u,\"wireRead\":%u,\"wireWrite\":%u,\"lastWireAddr\":%u},"
 "\"se07\":{\"firstFault\":%u,\"badOp\":%u,\"lastOp\":%u}}\n",
 !R41(quiet),R41(active),R41(keyboard),R41(mouse),R41(drops),!R41(noattach),R41(usb61)?"false":"true",R41(claimed),R41(online),R41(commands),R41(blocks),R41(errors),R41(cc),
 R41(eth),R41(disabled),R41(ethcmd),R41(link),R41(speed),R41(rx),R41(tx),R41(loss),
 R41(bt),R41(btchanges),R41(btfail),R41(btstart),R41(btphase),R41(btuart),R41(btfw),R41(btretry),R41(versionRetries),
 R41(floppy[0]),R41(floppy[1]),R41(iwm[0]),R41(iwm[1]),R41(last[0]),
 R41(scsi[0]),R41(scsi[1]),R41(ncr[0]),R41(ncr[1]),R41(last[1]),DGET(dbus.fault),DGET(dbus.bad),DGET(dbus.last));
}
