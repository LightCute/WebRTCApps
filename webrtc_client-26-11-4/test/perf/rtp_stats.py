import socket,select,time,json,sys
path=sys.argv[1]
s=socket.socket(socket.AF_UNIX); s.connect(path); s.setblocking(False)
s.sendall(b'get_stats\n'); end=time.time()+2.5
while time.time()<end:
    r,_,_=select.select([s],[],[],0.2)
    if not r: continue
    d=s.recv(65536)
    if not d: break
    for l in d.decode(errors='replace').splitlines():
        l=l.strip()
        if not l.startswith('{'): continue
        try: j=json.loads(l)
        except: continue
        for k in ('inbound_rtp','outbound_rtp'):
            if k in j: print(k, json.dumps(j[k], ensure_ascii=False))
