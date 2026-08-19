#!/usr/bin/env python3
"""Continuous Linux/A/B mixed Reticulum qualification over one ESP-NOW modem."""
from __future__ import annotations
import argparse, collections, hashlib, os, pathlib, resource, threading, time

import RNS
import serial

from esphome_reticulum_gateway.protocol import MessageType
from esphome_reticulum_gateway.retry import ProvenDuplicateReplay, retry_exact
from hardware_functional import CONTROLLER_PRIVATE, LEAVES, payload, prepare


def valid_payload(data: bytes):
    if len(data) not in (8,383) or data[0] not in (0xa1,0xb1): return False
    sequence=int.from_bytes(data[1:5],"little")
    return all(value==((i*17+len(data)+data[0]+sequence)&0xff) for i,value in enumerate(data[5:],5))


def response_key(data: bytes):
    return (data[0], int.from_bytes(data[1:5], "little")) if len(data) >= 5 else (0, -1)


def capture(port_name, output_path, stop, ready):
    with serial.Serial(port_name,115200,timeout=.1) as port,output_path.open("xb") as output:
        port.dtr=False; port.rts=True; time.sleep(.1); port.rts=False; ready.set()
        while not stop.is_set():
            data=port.read(4096)
            if data: output.write(data); output.flush()


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--modem",required=True); parser.add_argument("--leaf-a",required=True); parser.add_argument("--leaf-b",required=True)
    parser.add_argument("--transactions",type=int,default=1000); parser.add_argument("--state",type=pathlib.Path,required=True)
    parser.add_argument("--log",type=pathlib.Path,required=True); parser.add_argument("--leaf-a-log",type=pathlib.Path,required=True); parser.add_argument("--leaf-b-log",type=pathlib.Path,required=True)
    args=parser.parse_args(); args.log.parent.mkdir(parents=True,exist_ok=True)
    stop=threading.Event(); ready_a=threading.Event(); ready_b=threading.Event()
    threads=[threading.Thread(target=capture,args=(args.leaf_a,args.leaf_a_log,stop,ready_a),daemon=True),threading.Thread(target=capture,args=(args.leaf_b,args.leaf_b_log,stop,ready_b),daemon=True)]
    for thread in threads: thread.start()
    if not ready_a.wait(3) or not ready_b.wait(3): raise SystemExit("leaf capture did not start")
    time.sleep(1)
    with args.log.open("x",buffering=1) as log:
        def emit(line): print(line,flush=True); print(line,file=log,flush=True)
        local,_=prepare(args.state,args.modem,"A")
        rns=RNS.Reticulum(configdir=str(args.state),loglevel=RNS.LOG_WARNING)
        interface=next(i for i in RNS.Transport.interfaces if hasattr(i,"modem"))
        replay=ProvenDuplicateReplay(capacity=256,ttl=180); replay.install()
        incoming=RNS.Destination(local,RNS.Destination.IN,RNS.Destination.SINGLE,"mixed","rns")
        outgoing={}
        for name in ("A","B"):
            identity=RNS.Identity(create_keys=False); identity.load_public_key(LEAVES[name])
            outgoing[name]=RNS.Destination(identity,RNS.Destination.OUT,RNS.Destination.SINGLE,"mixed","rns")
        responses=collections.deque(); response_event=threading.Event(); seen=set()
        invalid=duplicates=wrong_destination=0
        def receive(data,packet):
            nonlocal invalid,duplicates
            raw=bytes(data); key=response_key(raw)
            if not valid_payload(raw): invalid+=1
            if key in seen: duplicates+=1
            else: seen.add(key)
            responses.append(raw); response_event.set()
        incoming.set_packet_callback(receive); incoming.set_proof_strategy(RNS.Destination.PROVE_ALL)
        attempts=collections.Counter(); failures=0; response_timeouts=0; start=time.monotonic(); rss_start=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        for transaction in range(args.transactions):
            target="A" if transaction%2==0 else "B"; length=8 if target=="A" else 383
            packet=RNS.Packet(outgoing[target],payload(transaction,length)); packet.pack(); original=bytes(packet.raw); digest=hashlib.sha256(original).hexdigest()[:16]
            delivered=threading.Event(); receipt=packet.send(); receipt.set_timeout(3); receipt.set_delivery_callback(lambda _:delivered.set())
            attempt=1
            while not delivered.wait(3.2) and attempt<7:
                attempt+=1; receipt,event=retry_exact(packet,transaction=transaction,attempt=attempt)
                if event.raw_sha256!=digest: raise RuntimeError("retry digest changed")
                receipt.set_timeout(3); receipt.set_delivery_callback(lambda _:delivered.set())
            attempts[attempt]+=1
            if not delivered.is_set(): failures+=1; emit(f"ERROR,retry_exhaustion,transaction={transaction},target={target},attempts={attempt}"); continue
            # Each leaf has its own zero-based transmit sequence.  Match the
            # complete response identity; an old response of the same size must
            # never satisfy a later transaction.  Allow the leaf's bounded
            # proof/retry cycle to complete before declaring it lost.
            expected_origin=0xa1 if target=="A" else 0xb1
            expected_length=383 if length==8 else 8
            expected_key=(expected_origin, transaction//2)
            deadline=time.monotonic()+24; matched=False
            while time.monotonic()<deadline and not matched:
                while responses:
                    response=responses.popleft()
                    if response_key(response)==expected_key and len(response)==expected_length: matched=True; break
                    wrong_destination+=1
                if not matched: response_event.wait(.2); response_event.clear()
            if not matched:
                response_timeouts+=1; failures+=1
                emit(f"ERROR,response_timeout,transaction={transaction},target={target},expected_sequence={expected_key[1]}")
            if (transaction+1)%100==0:
                rss=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
                emit(f"METRIC,checkpoint,transactions={transaction+1},failures={failures},responses={len(seen)},invalid={invalid},duplicates={duplicates},wrong_destination={wrong_destination},rss_kb={rss}")
        time.sleep(1)
        status=interface.modem.request(MessageType.STATUS).payload; values=[int.from_bytes(status[i:i+4],"little") for i in range(0,len(status),4)]
        rss_end=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss; elapsed=time.monotonic()-start
        emit("METRIC,retry_distribution,"+",".join(f"attempt{i}={attempts[i]}" for i in range(1,8)))
        logical_deliveries=args.transactions*2-failures
        emit(f"METRIC,linux_gateway_endurance,transactions={args.transactions},logical_deliveries={logical_deliveries},failures={failures},responses={len(seen)},response_timeouts={response_timeouts},invalid={invalid},duplicates={duplicates},wrong_destination={wrong_destination},replay_suppressed={replay.dispatches_suppressed},serial_inbound_drops={interface.inbound_drops},modem_busy_retries={interface.modem.metrics.busy_retries},modem_queue_drops={values[3]},modem_tx_frames={values[4]},modem_rx_frames={values[0]},rss_start_kb={rss_start},rss_end_kb={rss_end},elapsed_s={elapsed:.3f}")
        ok=failures==response_timeouts==invalid==duplicates==wrong_destination==interface.inbound_drops==values[3]==0 and len(seen)==args.transactions
        emit(f"METRIC,linux_gateway_endurance_pass,{int(ok)}")
        replay.uninstall(); RNS.Transport.detach_interfaces(); stop.set()
        for thread in threads: thread.join(1)
        return 0 if ok else 2

if __name__=="__main__": raise SystemExit(main())
