#!/usr/bin/env python3
"""Read CR86 counters or request one allowlisted action on the local SE."""
import argparse, getpass, http.client, ipaddress, json, time
routes={'status':'','bt-start':'/bt/start','eth-on':'/eth/on','eth-off':'/eth/off',
        'usb-on':'/usb/on','usb-off':'/usb/off','trace-on':'/trace/on','trace-off':'/trace/off'}
scan={'scsi-scan':'/scan','scan-status':'','scan-stop':'/cancel'}
reads={'read-floppy':'/floppy','read-scsi':'/scsi','read-status':'','read-stop':'/cancel'}
routes.update(reads)
routes.update(scan)
checks={'probe-status':'','floppy-on':'/floppy/on','floppy-off':'/floppy/off',
        'scsi-on':'/scsi/on','scsi-off':'/scsi/off'}
routes.update(checks)
mount={'diagnostics':'',**{'mount-'+str(i):'/mount/'+str(i) for i in range(7)}}
routes.update(mount)
managed={'jack-test':'/jack/test','storage':'','fd-enable':'/floppy/on','fd-disable':'/floppy/off','fd-retry':'/floppy/probe','sc-enable':'/scsi/on','sc-disable':'/scsi/off','sc-retry':'/scsi/scan'}
routes.update(managed)
sched={'scsi-timing':'','scsi-baseline':'/baseline','scsi-adaptive':'/adaptive'}
routes.update(sched)
routes['floppy-trace']=''
def describe(data):
    sc=data.get('scsi',{})
    if 'targets' not in sc:return
    fields='id status bytes blocks block0 mapEntries lastLbaRead complete signature crc32'.split()
    sc['targets']=[dict(zip(fields,t,strict=True)) for t in sc['targets']]
    for d in [data['floppy'],*sc['targets']]:
        d['signatureHex']='%04X'%d['signature']
        d['crcHex']='%08X'%d['crc32']
        d['hfsSignature']=d.get('result',d.get('complete'))==1 and d['signature']==0x4244
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('host',type=ipaddress.IPv4Address)
    p.add_argument('action',nargs='?',choices=routes,default='status')
    p.add_argument('--samples',type=int,default=1,help='1 to 60 snapshots, five seconds apart')
    args=p.parse_args()
    if not 1<=args.samples<=60 or not any(args.host in ipaddress.ip_network(a)
           for a in ['10.0.0.0/8','172.16.0.0/12','192.168.0.0/16']):p.error('Use the SE LAN IPv4 address and 1 to 60 samples')
    base='/cr86' if args.action=='floppy-trace' else '/cr70' if args.action in sched else '/cr49' if args.action in managed else '/cr47' if args.action in mount else '/cr46' if args.action in reads else '/cr45' if args.action in scan else '/cr44' if args.action in checks else '/cr41'
    token=getpass.getpass('Aurora68 remote token (hidden) ')
    if not token: p.error('Token required')
    for i in range(args.samples):
        if i:time.sleep(5)
        route=routes[args.action] if not i else ''
        conn=http.client.HTTPConnection(str(args.host),8068,timeout=5)
        try:
            conn.request('POST' if route else 'GET',base+route,headers={'X-Aurora-Token':token})
            response=conn.getresponse()
            if response.status!=200:raise SystemExit('HTTP '+str(response.status))
            data=json.loads(response.read(4096))
            if data.get('kernel')!='CR86':raise SystemExit('Unexpected firmware response')
            if base=='/cr46':describe(data)
            print(json.dumps(data,indent=2 if args.samples==1 else None),flush=True)
        finally:conn.close()
if __name__=='__main__':main()
