#!/usr/bin/env python3
"""Reset a configured modem repeatedly and verify host-driven reconfiguration."""
import argparse, pathlib, time
from esphome_reticulum_gateway.modem import EspNowSerialInterface
from esphome_reticulum_gateway.protocol import MessageType

PUBLIC=bytes.fromhex("bf9a83a93e8b7d557155485876799c3021ef9675c769fa89f2c79ef1ec213531e1fc434bfb894883377d08a7c0e14d6482805d3ded8cc250e9375c3fc4a5bc02")
EXPECTED=bytes.fromhex("e68423d99d10")

def main():
    parser=argparse.ArgumentParser(); parser.add_argument("--modem",required=True); parser.add_argument("--cycles",type=int,default=20); parser.add_argument("--log",type=pathlib.Path,required=True)
    args=parser.parse_args(); args.log.parent.mkdir(parents=True,exist_ok=True)
    modem=EspNowSerialInterface(args.modem,channel=1,public_identity=PUBLIC); modem.start()
    with args.log.open("x",buffering=1) as log:
        def emit(value): print(value,flush=True); print(value,file=log,flush=True)
        if not modem.wait_ready(8): raise SystemExit("initial modem configuration failed")
        passed=0
        for cycle in range(1,args.cycles+1):
            modem._configured.clear(); port=modem._serial
            port.dtr=False; port.rts=True; time.sleep(.1); port.rts=False
            ready=modem.wait_ready(8)
            hello=modem.request(MessageType.HELLO) if ready else None
            mac=hello.payload[-6:] if hello and len(hello.payload)==15 else b""
            status=modem.request(MessageType.STATUS) if ready else None
            ok=ready and mac==EXPECTED and status.type==MessageType.STATUS
            values=[int.from_bytes(status.payload[i:i+4],"little") for i in range(0,len(status.payload),4)] if status else []
            heap=values[12] if len(values)>13 else 0; minimum=values[13] if len(values)>13 else 0
            passed+=int(ok); emit(f"EVENT,modem_restart,cycle={cycle},ready={int(ready)},mac={mac.hex()},free_heap={heap},minimum_heap={minimum},ok={int(ok)}")
        emit(f"METRIC,modem_restart_recovery,{passed},cycles={args.cycles},reconfigurations={modem.metrics.reconfigurations}")
    modem.close(); return 0 if passed==args.cycles else 2

if __name__=="__main__": raise SystemExit(main())
