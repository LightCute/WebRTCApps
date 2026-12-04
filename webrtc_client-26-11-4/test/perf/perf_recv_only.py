#!/usr/bin/env python3
"""PC 只接收板卡视频：隔离 NVDEC/软解接收路径。"""
import argparse, os, sys, time
_TEST_ROOT=os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT,'common','harness.py')):
    parent=os.path.dirname(_TEST_ROOT)
    if parent==_TEST_ROOT: break
    _TEST_ROOT=parent
sys.path.insert(0,_TEST_ROOT)
import perf_cross_params as pcp
from ui.common.cross_fixture import CrossCluster

def main():
    ap=argparse.ArgumentParser(); ap.add_argument('--codec',choices=['auto','h265_sw','h264_sw'],default='auto'); ap.add_argument('--transport',default='host'); args=ap.parse_args()
    os.environ['WEBRTC_VIDEO_CODEC']=args.codec
    cluster=CrossCluster(9980,args.transport).start()
    try:
        pc=cluster.daemon('a'); board=cluster.board
        pcs=cluster.register(pc,'recv_pc'); bs=cluster.register(board,'recv_board')
        if not pcs or not bs: raise RuntimeError('register failed')
        bid=bs.get('id',0)
        dev=pcp.pick_device(pcp.devices(board),'camera')
        ok,err=pcp.apply_device_and_profile(board,dev['id'],1920,1080,30)
        if not ok: raise RuntimeError(err)
        pc.send('call %d'%bid)
        for c in (pc,board):
            if pcp.wait_event(c,'peer_connection.state',lambda e:e.get('state')=='connected',30) is None: raise RuntimeError('not connected')
        board.send('video_on')
        if pcp.wait_event(pc,'remote_video.started',timeout=25) is None: raise RuntimeError('no remote video')
        time.sleep(3)
        a=pcp.snapshot(pc); t=time.time()
        time.sleep(10)
        b=pcp.snapshot(pc); dt=time.time()-t
        def dec(s):
            for x in s.get('inbound_rtp',[]):
                if x.get('kind')=='video': return int(x.get('frames_decoded') or 0),int(x.get('frames_dropped') or 0),int(x.get('packets_lost') or 0)
            return 0,0,0
        d0=dec(a); d1=dec(b)
        print('codec',args.codec,'decoded fps',(d1[0]-d0[0])/dt,'dropped',d1[1]-d0[1],'lost',d1[2]-d0[2])
        return 0
    finally:
        cluster.stop()
if __name__=='__main__': sys.exit(main())
