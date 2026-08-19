#!/usr/bin/env python3
"""Guard the documented Channel qualification decision for the pinned source."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
MICRO = ROOT / "upstream" / "microReticulum" / "src" / "microReticulum"


class ChannelSourceGateTest(unittest.TestCase):
    def test_pinned_microreticulum_channel_is_not_implemented(self):
        header = (MICRO / "Channel.h").read_text()
        source = (MICRO / "Channel.cpp").read_text()
        link_header = (MICRO / "Link.h").read_text()
        link_source = (MICRO / "Link.cpp").read_text()

        self.assertNotIn("register_message_type", header)
        self.assertNotIn("send(", header)
        self.assertNotIn("_receive(", header)
        self.assertNotIn("Channel::", source)
        self.assertIn("//z const Channel& get_channel();", link_header)
        self.assertIn("/*z\n\t\t\t\tcase Type::Packet::CHANNEL:", link_source)


if __name__ == "__main__":
    unittest.main()
