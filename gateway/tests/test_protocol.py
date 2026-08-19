import unittest
from esphome_reticulum_gateway.protocol import *

class ProtocolTest(unittest.TestCase):
 def test_exact_vector(self):
  f=Frame(MessageType.PACKET_TX, 0x1234, b"\x01\x00\x02")
  self.assertEqual(encode(f).hex(), "04010203043412010402c32500")
  self.assertEqual(decode(encode(f)[:-1]), f)
 def test_boundaries_and_resync(self):
  d=StreamDecoder()
  for n in (1,250,251,499,500):
   f=Frame(MessageType.PACKET_TX, n & 0xffff, bytes((x % 251 for x in range(n))))
   self.assertEqual(d.feed(encode(f)), [f])
  good=Frame(MessageType.HELLO, 7, b"ok")
  self.assertEqual(d.feed(b"garbage\0"+encode(good)), [good]); self.assertEqual(d.errors,1)
 def test_corruption_and_wrap(self):
  f=Frame(MessageType.STATUS, 0xffff, b"x")
  bad=bytearray(encode(f)); bad[3]^=1
  d=StreamDecoder(); self.assertEqual(d.feed(bytes(bad)+encode(Frame(MessageType.STATUS,0,b"y"))),[Frame(MessageType.STATUS,0,b"y")])
  self.assertGreaterEqual(d.errors,1)
 def test_oversize_is_discarded_until_delimiter(self):
  d=StreamDecoder(); good=Frame(MessageType.HELLO,9,b"")
  self.assertEqual(d.feed(b"x"*600+b"\0"+encode(good)),[good])
  self.assertEqual(d.errors,1)
 def test_rejects_unknown_type_version_and_length(self):
  valid=bytearray(cobs_decode(encode(Frame(MessageType.HELLO))[:-1]))
  for offset,value in ((0,2),(1,0xff)):
   raw=bytearray(valid); raw[offset]=value; raw[-2:]=crc16_x25(raw[:-2]).to_bytes(2,"little")
   with self.assertRaises(ValueError): decode(cobs_encode(raw))
  with self.assertRaises(ValueError): encode(Frame(MessageType.PACKET_TX,0,b"x"*501))
