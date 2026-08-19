import queue
import unittest
from unittest.mock import Mock, patch

from esphome_reticulum_gateway.modem import EspNowSerialInterface, ModemError, RxMetadata
from esphome_reticulum_gateway.protocol import Frame, MessageType


class ModemTest(unittest.TestCase):
    def test_packet_receive_is_exact_and_bounded(self):
        seen=[]; modem=EspNowSerialInterface("fake",packet_callback=seen.append)
        payload=bytes(range(250))+bytes(range(233))
        modem._deliver(Frame(MessageType.PACKET_RX,0,payload))
        self.assertEqual(seen,[payload])
        modem._deliver(Frame(MessageType.PACKET_RX,0,b""))
        self.assertEqual(modem.metrics.protocol_errors,1)

    def test_packet_receive_metadata_is_separate_from_rns_bytes(self):
        seen=[]; metadata=[]
        modem=EspNowSerialInterface("fake",packet_callback=seen.append,metadata_callback=metadata.append)
        packet=bytes(range(250))+bytes(range(233))
        envelope=bytes.fromhex("761f5f64120c")+b"\x80"+len(packet).to_bytes(2,"little")+b"\x02\x02"+packet
        modem._deliver(Frame(MessageType.PACKET_RX_META,0,envelope))
        self.assertEqual(seen,[packet])
        self.assertEqual(metadata[0].source_mac,bytes.fromhex("761f5f64120c"))
        self.assertIsNone(metadata[0].rssi); self.assertEqual(metadata[0].raw_length,483)
        self.assertEqual(metadata[0].physical_frames,2); self.assertTrue(metadata[0].reassembled)
        self.assertTrue(metadata[0].raw_sha256)

    def test_response_correlation(self):
        modem=EspNowSerialInterface("fake"); response=queue.Queue(maxsize=2)
        modem._pending[23]=response
        expected=Frame(MessageType.TX_RESULT,23,b"\0")
        modem._deliver(expected)
        self.assertEqual(response.get_nowait(),expected)

    def test_configuration_requires_public_only(self):
        with self.assertRaises(ValueError): EspNowSerialInterface("fake",public_identity=b"private")
        modem=EspNowSerialInterface("fake",channel=1,public_identity=b"p"*64)
        modem.request=Mock(return_value=Frame(MessageType.TX_RESULT,1,b"\0"))
        self.assertEqual(modem.configure(1,b"p"*64).type,MessageType.TX_RESULT)

    @patch("esphome_reticulum_gateway.modem.time.sleep")
    def test_packet_send_retries_only_queue_full(self, sleep):
        modem=EspNowSerialInterface("fake")
        accepted=Frame(MessageType.TX_RESULT,2,b"\0")
        modem.request=Mock(side_effect=[ModemError(4),ModemError(4),accepted])
        self.assertIs(modem.send_packet(b"packet"),accepted)
        self.assertEqual(modem.metrics.busy_retries,2)
        self.assertEqual(sleep.call_count,2)

    def test_packet_send_does_not_retry_other_errors(self):
        modem=EspNowSerialInterface("fake")
        modem.request=Mock(side_effect=ModemError(1))
        with self.assertRaisesRegex(ModemError,"01"):
            modem.send_packet(b"packet")
        self.assertEqual(modem.request.call_count,1)
