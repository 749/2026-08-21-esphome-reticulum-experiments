import argparse, importlib.resources, json, logging, pathlib, shutil, signal, time, yaml

import RNS

from .native_api import GatewayNodeConfig, NativeAPIGateway
from .lifecycle import attached_modem_snapshot, reset_attached_modem

def _prepare(config):
    state = pathlib.Path(config["reticulum"].get("state_dir", "/var/lib/esphome-reticulum"))
    state.mkdir(parents=True, exist_ok=True)
    identity_path = pathlib.Path(config["reticulum"].get("identity_file", state / "identity"))
    if not identity_path.exists():
        identity = RNS.Identity(); identity.to_file(str(identity_path)); identity_path.chmod(0o600)
    interface_dir = state / "interfaces"; interface_dir.mkdir(exist_ok=True)
    source = importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source, interface_dir / "EspNowInterface.py")
    rns_config = state / "config"
    serial = config["serial"]; espnow = config["espnow"]
    rns_config.write_text(
        "[reticulum]\n"
        f"  enable_transport = {'Yes' if config['reticulum'].get('enable_transport', True) else 'No'}\n"
        "  share_instance = No\n\n"
        "[interfaces]\n"
        "  [[ESP-NOW Shared Medium]]\n"
        "    type = EspNowInterface\n"
        "    enabled = Yes\n"
        "    mode = full\n"
        f"    port = {serial['device']}\n"
        f"    speed = {serial.get('baud', 921600)}\n"
        f"    channel = {espnow.get('channel', 1)}\n"
        f"    identity_file = {identity_path}\n"
    )
    return state

def main():
    parser=argparse.ArgumentParser(); parser.add_argument("config"); args=parser.parse_args()
    config=yaml.safe_load(pathlib.Path(args.config).read_text())
    logging.basicConfig(level=config.get("logging",{}).get("level","INFO").upper())
    state = _prepare(config)
    reticulum = RNS.Reticulum(configdir=str(state), loglevel=config.get("reticulum", {}).get("loglevel", RNS.LOG_NOTICE))
    node_values = config.get("nodes")
    if not isinstance(node_values, list) or not node_values:
        raise ValueError("configuration requires a non-empty nodes list")
    gateway = NativeAPIGateway([GatewayNodeConfig.from_dict(value) for value in node_values])
    gateway.start()
    stopping = False
    reset_modem = False
    snapshot_modem = False
    def stop(*_):
        nonlocal stopping; stopping = True
    def request_modem_reset(*_):
        nonlocal reset_modem; reset_modem = True
    def request_modem_snapshot(*_):
        nonlocal snapshot_modem; snapshot_modem = True
    signal.signal(signal.SIGTERM, stop); signal.signal(signal.SIGINT, stop)
    if hasattr(signal, "SIGUSR1"):
        signal.signal(signal.SIGUSR1, request_modem_reset)
    if hasattr(signal, "SIGUSR2"):
        signal.signal(signal.SIGUSR2, request_modem_snapshot)
    metrics_interval = float(config.get("logging", {}).get("metrics_interval", 60))
    next_metrics = time.monotonic() + metrics_interval
    try:
        while not stopping:
            time.sleep(.5)
            if reset_modem:
                reset_modem = False
                logging.warning("resetting attached modem after SIGUSR1")
                if not reset_attached_modem():
                    logging.error("attached modem did not recover before timeout")
                else:
                    logging.info("attached modem reset and reconfiguration complete")
            if snapshot_modem:
                snapshot_modem = False
                try:
                    logging.info("modem_metrics=%s", json.dumps(attached_modem_snapshot(), sort_keys=True))
                except Exception as error:
                    # Diagnostics must never terminate the serving gateway.
                    logging.warning("could not snapshot attached modem: %s", error)
            if metrics_interval > 0 and time.monotonic() >= next_metrics:
                logging.info("gateway_metrics=%s", json.dumps(gateway.snapshots(), sort_keys=True))
                next_metrics = time.monotonic() + metrics_interval
    finally:
        gateway.stop()
        RNS.Transport.detach_interfaces()
if __name__ == "__main__": main()
