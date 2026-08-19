import unittest
from unittest.mock import Mock, patch

from esphome_reticulum_gateway.lifecycle import attached_modem_snapshot, reset_attached_modem
from esphome_reticulum_gateway.modem import ModemMetrics


class LifecycleTest(unittest.TestCase):
    @patch("esphome_reticulum_gateway.lifecycle.RNS.Transport.interfaces", new_callable=list)
    def test_snapshot_uses_physical_and_host_counters(self, interfaces):
        modem = Mock(_serial=Mock())
        modem.request.return_value.payload = b"".join(value.to_bytes(4, "little") for value in range(14))
        modem.metrics = ModemMetrics(reconnects=1, reconfigurations=2, busy_retries=3)
        interfaces.append(Mock(modem=modem))
        result = attached_modem_snapshot()
        self.assertEqual(result["rx_frames"], 0)
        self.assertEqual(result["minimum_free_heap"], 13)
        self.assertEqual(result["host"]["busy_retries"], 3)
    @patch("esphome_reticulum_gateway.lifecycle.time.sleep")
    @patch("esphome_reticulum_gateway.lifecycle.RNS.Transport.interfaces", new_callable=list)
    def test_reset_uses_existing_serial_reader(self, interfaces, sleep):
        port = Mock()
        modem = Mock(_serial=port)
        modem.wait_ready.return_value = True
        interfaces.append(Mock(modem=modem))
        self.assertTrue(reset_attached_modem(9))
        modem._configured.clear.assert_called_once_with()
        self.assertFalse(port.dtr)
        self.assertFalse(port.rts)
        modem.wait_ready.assert_called_once_with(9)

    @patch("esphome_reticulum_gateway.lifecycle.RNS.Transport.interfaces", new_callable=list)
    def test_reset_requires_attached_modem(self, interfaces):
        with self.assertRaisesRegex(RuntimeError, "no attached"):
            reset_attached_modem()
