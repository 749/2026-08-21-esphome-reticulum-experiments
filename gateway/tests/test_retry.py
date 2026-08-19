import hashlib
import unittest
from unittest.mock import patch

import RNS
from esphome_reticulum_gateway.retry import ProvenDuplicateReplay, retry_exact


class FakePacket:
    sent=True; packed=True; raw=b"opaque-rns-packet"; packet_hash=b"hash"
    receipt=None


class RetryTest(unittest.TestCase):
    def test_exact_retry_does_not_repack_or_mutate(self):
        packet=FakePacket()
        def outbound(value):
            value.receipt="new receipt"; return True
        with patch.object(RNS.Transport,"outbound",side_effect=outbound):
            receipt,event=retry_exact(packet,transaction=17,attempt=2)
        self.assertEqual(receipt,"new receipt"); self.assertEqual(packet.raw,b"opaque-rns-packet")
        self.assertEqual(event.packet_hash,b"hash"); self.assertEqual(event.raw_length,17)
        self.assertEqual(event.raw_sha256,hashlib.sha256(packet.raw).hexdigest()[:16])

    def test_proven_duplicate_replays_proof_without_accepting_dispatch(self):
        destination=type("D",(),{"hash":b"destination","type":RNS.Destination.SINGLE})()
        packet=type("P",(),{"packet_hash":b"packet","packet_type":RNS.Packet.DATA,
                            "destination_hash":b"destination","destination_type":RNS.Destination.SINGLE,
                            "destination":None,"prove":lambda self:setattr(self,"proved",True)})()
        replay=ProvenDuplicateReplay(); replay.remember(packet,destination)
        with patch.object(RNS.Transport,"packet_filter",return_value=False):
            replay.install()
            try: self.assertFalse(RNS.Transport.packet_filter(packet))
            finally: replay.uninstall()
        self.assertTrue(packet.proved); self.assertEqual(replay.proofs_replayed,1)
        self.assertEqual(replay.dispatches_suppressed,1)

