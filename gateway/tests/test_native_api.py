import socket
import unittest

from esphome_reticulum_gateway.native_api import (
    API_MESSAGE_CAPACITY,
    BufferRecordDecoder,
    GatewayNodeConfig,
    NativeAPIGateway,
    ProtocolError,
    TCPFrameDecoder,
    _ByteQueue,
    encode_buffer_record,
    encode_tcp_frame,
)


class FramingTest(unittest.TestCase):
    def test_tcp_to_buffer_roundtrip_handles_fragmentation_and_batching(self):
        wire = encode_tcp_frame(1, b"hello") + encode_tcp_frame(300, b"")
        decoder = TCPFrameDecoder()
        self.assertEqual(decoder.feed(wire[:2]), [])
        self.assertEqual(decoder.feed(wire[2:]), [(1, b"hello"), (300, b"")])
        records = b"".join(encode_buffer_record(kind, body) for kind, body in [(1, b"hello"), (300, b"")])
        buffer_decoder = BufferRecordDecoder()
        self.assertEqual(buffer_decoder.feed(records[:5]), [])
        self.assertEqual(buffer_decoder.feed(records[5:]), [(1, b"hello"), (300, b"")])

    def test_large_logical_message_has_no_channel_mdu_ceiling(self):
        body = bytes((index * 193 + 7) & 0xFF for index in range(1004))
        self.assertEqual(TCPFrameDecoder().feed(encode_tcp_frame(7, body)), [(7, body)])
        self.assertEqual(BufferRecordDecoder().feed(encode_buffer_record(7, body)), [(7, body)])

    def test_rejects_noise_oversize_and_invalid_varint(self):
        with self.assertRaisesRegex(ProtocolError, "plaintext"):
            TCPFrameDecoder().feed(b"\x01\x00\x00")
        with self.assertRaisesRegex(ProtocolError, "exceeds"):
            TCPFrameDecoder().feed(b"\x00" + b"\x80" * 4 + b"\x01")
        with self.assertRaises(ProtocolError):
            encode_buffer_record(1, b"x" * (API_MESSAGE_CAPACITY + 1))

    def test_byte_queue_is_bounded_without_silent_drop(self):
        queue = _ByteQueue(5)
        self.assertTrue(queue.put(b"123"))
        self.assertFalse(queue.put(b"456"))
        self.assertEqual(queue.get(), b"123")


class ConfigurationTest(unittest.TestCase):
    def test_explicit_bounded_nodes(self):
        node = GatewayNodeConfig.from_dict({
            "name": "a", "public_key": "11" * 64,
            "listen_host": "127.0.0.1", "listen_port": 6053,
        })
        self.assertEqual(node.listen_port, 6053)
        with self.assertRaisesRegex(ValueError, "unique"):
            NativeAPIGateway([node, node])

    def test_unknown_configuration_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "unknown"):
            GatewayNodeConfig.from_dict({"name": "a", "public_key": "11" * 64,
                                         "listen_port": 6053, "surprise": True})


if __name__ == "__main__":
    unittest.main()
