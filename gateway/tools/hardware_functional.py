#!/usr/bin/env python3
"""One-process Linux <-> leaf functional hardware gate with preserved metrics."""
from __future__ import annotations
import argparse, hashlib, importlib.resources, pathlib, shutil, threading, time

import RNS
import serial
from esphome_reticulum_gateway.protocol import MessageType
from esphome_reticulum_gateway.retry import ProvenDuplicateReplay

CONTROLLER_PRIVATE = bytes.fromhex(
    "e043628f2647820e8746246e09bcfc171f1c65cfaf85940cf6b298eea6b72d43"
    "cbb453371d86c4fb9c9b61c66f207c681a7d45bfa465532dc9bfec7933f25968")
LEAVES = {
    "A": bytes.fromhex("fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"),
    "B": bytes.fromhex("816491a044f014012f17c0bb59323f4676024ea21e0d2bb000c43a6f4fedd41c1bf2e6d4cbf91c7d7918b3c1522859fb683d299006d8c95915b905c22e495f08"),
}

def payload(sequence, length):
    data=bytearray(length); data[0]=0xc0; data[1:5]=sequence.to_bytes(4,"little")
    for i in range(5,length): data[i]=(i*17+length+0xc0+sequence)&0xff
    return bytes(data)

def prepare(state, modem, target):
    state.mkdir(parents=True,exist_ok=True); (state/"interfaces").mkdir(exist_ok=True)
    identity=RNS.Identity.from_bytes(CONTROLLER_PRIVATE); identity.to_file(str(state/"identity")); (state/"identity").chmod(0o600)
    source=importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source,state/"interfaces"/"EspNowInterface.py")
    (state/"config").write_text(
        "[reticulum]\n  enable_transport = No\n  share_instance = No\n\n[interfaces]\n"
        "  [[ESP-NOW Shared Medium]]\n    type = EspNowInterface\n    enabled = Yes\n    mode = full\n"
        f"    port = {modem}\n    speed = 921600\n    channel = 1\n    identity_file = {state/'identity'}\n")
    remote=RNS.Identity(create_keys=False); remote.load_public_key(LEAVES[target]); return identity,remote

def main():
    parser=argparse.ArgumentParser(); parser.add_argument("--modem",required=True); parser.add_argument("--target",choices=LEAVES,required=True)
    parser.add_argument("--state",type=pathlib.Path,required=True); parser.add_argument("--log",type=pathlib.Path,required=True)
    parser.add_argument("--leaf-port"); parser.add_argument("--leaf-log",type=pathlib.Path)
    parser.add_argument("--drop-linux-proofs",type=int,default=0)
    parser.add_argument("--drop-linux-data",type=int,default=0)
    args=parser.parse_args(); args.log.parent.mkdir(parents=True,exist_ok=True)
    with args.log.open("x",buffering=1) as log:
        def emit(line): print(line,flush=True); print(line,file=log,flush=True)
        leaf_stop=threading.Event(); leaf_thread=None
        if args.leaf_port:
            if not args.leaf_log: raise ValueError("--leaf-log is required with --leaf-port")
            args.leaf_log.parent.mkdir(parents=True,exist_ok=True)
            def capture_leaf():
                with serial.Serial(args.leaf_port,115200,timeout=.1) as port,args.leaf_log.open("xb") as output:
                    port.dtr=False; port.rts=True; time.sleep(.1); port.rts=False
                    while not leaf_stop.is_set():
                        data=port.read(4096)
                        if data: output.write(data); output.flush()
            leaf_thread=threading.Thread(target=capture_leaf,daemon=True); leaf_thread.start(); time.sleep(1)
        local,remote=prepare(args.state,args.modem,args.target)
        rns=RNS.Reticulum(configdir=str(args.state),loglevel=RNS.LOG_NOTICE)
        interface=next(i for i in RNS.Transport.interfaces if hasattr(i,"modem"))
        dropped_linux_proofs=0; dropped_linux_data=0
        if args.drop_linux_proofs or args.drop_linux_data:
            original_outgoing=interface.process_outgoing
            def fault_outgoing(data):
                nonlocal dropped_linux_proofs,dropped_linux_data
                if data and data[0]&0x03==RNS.Packet.PROOF and dropped_linux_proofs<args.drop_linux_proofs:
                    dropped_linux_proofs+=1; emit(f"EVENT,injected_linux_proof_drop,{dropped_linux_proofs}"); return
                if data and data[0]&0x03==RNS.Packet.DATA and dropped_linux_data<args.drop_linux_data:
                    dropped_linux_data+=1; emit(f"EVENT,injected_linux_data_drop,{dropped_linux_data}"); return
                return original_outgoing(data)
            interface.process_outgoing=fault_outgoing
        replay=ProvenDuplicateReplay(); replay.install()
        incoming=RNS.Destination(local,RNS.Destination.IN,RNS.Destination.SINGLE,"mixed","rns")
        outgoing=RNS.Destination(remote,RNS.Destination.OUT,RNS.Destination.SINGLE,"mixed","rns")
        received=[]; receive_event=threading.Event()
        def receive(data,packet):
            received.append(bytes(data)); receive_event.set()
            emit(f"EVENT,linux_rx,length={len(data)},raw_hash={hashlib.sha256(packet.raw).hexdigest()[:16]}")
        incoming.set_packet_callback(receive); incoming.set_proof_strategy(RNS.Destination.PROVE_ALL)
        sequence=1
        for length in (8,383):
            data=payload(sequence,length); packet=RNS.Packet(outgoing,data); packet.pack(); raw=bytes(packet.raw)
            emit(f"EVENT,linux_tx,target={args.target},sequence={sequence},plaintext={length},raw={len(raw)},raw_hash={hashlib.sha256(raw).hexdigest()[:16]}")
            receipt=packet.send(); delivered=threading.Event()
            receipt.set_delivery_callback(lambda _: delivered.set()); receipt.set_timeout(3)
            attempts=1
            while not delivered.wait(3) and attempts < 7:
                attempts+=1
                before=bytes(packet.raw); receipt=RNS.Transport.outbound(packet) and packet.receipt
                if bytes(packet.raw)!=before: raise RuntimeError("retry bytes changed")
                receipt.set_delivery_callback(lambda _: delivered.set()); receipt.set_timeout(3)
                emit(f"EVENT,linux_retry,sequence={sequence},attempt={attempts},raw_hash={hashlib.sha256(before).hexdigest()[:16]}")
            emit(f"METRIC,linux_to_{args.target.lower()}_{length},{int(delivered.is_set())},attempts={attempts},raw={len(raw)}")
            if not delivered.is_set(): raise SystemExit(2)
            sequence+=1
        deadline=time.monotonic()+12
        while len(received)<2 and time.monotonic()<deadline: receive_event.wait(.5); receive_event.clear()
        emit(f"METRIC,{args.target.lower()}_to_linux_received,{len(received)}")
        time.sleep(1)
        status=interface.modem.request(MessageType.STATUS).payload
        values=[int.from_bytes(status[i:i+4],"little") for i in range(0,len(status),4)]
        emit(f"METRIC,modem_radio,rx_frames={values[0]},rx_packets={values[1]},rx_fragments={values[2]},rx_queue_drop={values[3]},tx_frames={values[4]},tx_packets={values[5]},tx_callback_fail={values[6]}")
        emit(f"METRIC,linux_interface,rx_bytes={interface.rxb},tx_bytes={interface.txb},inbound_drops={interface.inbound_drops}")
        emit(f"METRIC,linux_duplicate_replay,seen={replay.duplicates_seen},suppressed={replay.dispatches_suppressed},proofs={replay.proofs_replayed},application_dispatch={len(received)},injected_proof_drops={dropped_linux_proofs}")
        emit(f"METRIC,linux_data_loss,injected={dropped_linux_data}")
        replay.uninstall()
        RNS.Transport.detach_interfaces()
        leaf_stop.set()
        if leaf_thread: leaf_thread.join(1)
        return 0 if len(received)>=2 else 3

if __name__=="__main__": raise SystemExit(main())
