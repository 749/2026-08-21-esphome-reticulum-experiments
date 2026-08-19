#include <Arduino.h>
#include <microReticulum.h>

#include "mac_role_espnow_interface.h"

static const uint8_t CONTROLLER_PRIVATE[64] = {
    0xe0,0x43,0x62,0x8f,0x26,0x47,0x82,0x0e,0x87,0x46,0x24,0x6e,0x09,0xbc,0xfc,0x17,
    0x1f,0x1c,0x65,0xcf,0xaf,0x85,0x94,0x0c,0xf6,0xb2,0x98,0xee,0xa6,0xb7,0x2d,0x43,
    0xcb,0xb4,0x53,0x37,0x1d,0x86,0xc4,0xfb,0x9c,0x9b,0x61,0xc6,0x6f,0x20,0x7c,0x68,
    0x1a,0x7d,0x45,0xbf,0xa4,0x65,0x53,0x2d,0xc9,0xbf,0xec,0x79,0x33,0xf2,0x59,0x68};
static const uint8_t CONTROLLER_PUBLIC[64] = {
    0xbf,0x9a,0x83,0xa9,0x3e,0x8b,0x7d,0x55,0x71,0x55,0x48,0x58,0x76,0x79,0x9c,0x30,
    0x21,0xef,0x96,0x75,0xc7,0x69,0xfa,0x89,0xf2,0xc7,0x9e,0xf1,0xec,0x21,0x35,0x31,
    0xe1,0xfc,0x43,0x4b,0xfb,0x89,0x48,0x83,0x37,0x7d,0x08,0xa7,0xc0,0xe1,0x4d,0x64,
    0x82,0x80,0x5d,0x3d,0xed,0x8c,0xc2,0x50,0xe9,0x37,0x5c,0x3f,0xc4,0xa5,0xbc,0x02};
static const uint8_t NODE_PUBLIC[64] = {
    0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
    0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
    0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
    0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};

static constexpr uint16_t HELLO_RESPONSE = 2;
static constexpr uint16_t LIST_REQUEST = 11;
static constexpr uint16_t LIST_BINARY = 12;
static constexpr uint16_t LIST_SENSOR = 16;
static constexpr uint16_t LIST_SWITCH = 17;
static constexpr uint16_t LIST_DONE = 19;
static constexpr uint16_t SUBSCRIBE_REQUEST = 20;
static constexpr uint16_t BINARY_STATE = 21;
static constexpr uint16_t SENSOR_STATE = 25;
static constexpr uint16_t SWITCH_STATE = 26;
static constexpr uint16_t SWITCH_COMMAND = 33;

static RNS::Reticulum rns(RNS::Type::NONE);
static RNS::Identity local_identity(RNS::Type::NONE), node_identity(RNS::Type::NONE);
static RNS::Destination incoming(RNS::Type::NONE), outgoing(RNS::Type::NONE);
static RNS::PacketReceipt receipt(RNS::Type::NONE);
static MacRoleEspNowInterface espnow("espnow-api-controller", 1);
static bool proof_pending = false;
static uint32_t sent_at = 0, switch_key = 0, packet_id = 0;
static bool saw_sensor_info = false, saw_binary_info = false, saw_switch_info = false;
static bool saw_initial_sensor = false, saw_initial_binary = false, saw_initial_switch = false;
static bool saw_live_sensor = false, saw_live_binary = false, saw_switch_on = false, saw_batch = false;
static uint32_t live_sensor_batch = 0, live_binary_batch = 0;
static uint16_t pending_request = 0;

static uint16_t read_u16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
static void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

static bool varint(const uint8_t *data, size_t length, size_t &offset, uint64_t &value) {
  value = 0;
  for (uint8_t shift = 0; shift < 64 && offset < length; shift += 7) {
    const uint8_t byte = data[offset++];
    value |= uint64_t(byte & 0x7f) << shift;
    if (!(byte & 0x80)) return true;
  }
  return false;
}

static bool numeric_field(const uint8_t *data, size_t length, uint32_t wanted, uint64_t &result) {
  size_t offset = 0;
  while (offset < length) {
    uint64_t tag;
    if (!varint(data, length, offset, tag)) return false;
    const uint32_t field = tag >> 3;
    const uint8_t wire = tag & 7;
    if (wire == 0) {
      uint64_t value;
      if (!varint(data, length, offset, value)) return false;
      if (field == wanted) { result = value; return true; }
    } else if (wire == 5) {
      if (offset + 4 > length) return false;
      const uint32_t value = uint32_t(data[offset]) | (uint32_t(data[offset + 1]) << 8) |
                             (uint32_t(data[offset + 2]) << 16) | (uint32_t(data[offset + 3]) << 24);
      offset += 4;
      if (field == wanted) { result = value; return true; }
    } else if (wire == 1) {
      if (offset + 8 > length) return false;
      offset += 8;
    } else if (wire == 2) {
      uint64_t n;
      if (!varint(data, length, offset, n) || n > length - offset) return false;
      offset += n;
    } else return false;
  }
  return false;
}

static bool send_record(uint16_t type, const uint8_t *body = nullptr, uint16_t body_length = 0) {
  if (proof_pending || body_length > 379) return false;
  uint8_t envelope[383]{};
  put16(envelope, body_length); put16(envelope + 2, type);
  if (body_length) memcpy(envelope + 4, body, body_length);
  RNS::Packet packet(outgoing, RNS::Bytes(envelope, body_length + 4));
  packet.pack(); sent_at = micros(); receipt = packet.receipt_send();
  if (!receipt) return false;
  receipt.set_timeout(2);
  receipt.set_delivery_callback([](const RNS::PacketReceipt &) {
    proof_pending = false;
    Serial.printf("METRIC,controller_proof_us,%lu\n", (unsigned long) (micros() - sent_at));
  });
  receipt.set_timeout_callback([](const RNS::PacketReceipt &) {
    proof_pending = false; Serial.println("METRIC,controller_proof_timeout,1");
  });
  proof_pending = true;
  Serial.printf("METRIC,controller_request_type,%u\n", type);
  return true;
}

static void send_hello() {
  static const uint8_t body[] = {0x0a, 0x0e, 'r','n','s','-','c','o','n','t','r','o','l','l','e','r',
                                 0x10, 0x01, 0x18, 0x0e};
  send_record(1, body, sizeof(body));
}

static void process_record(uint16_t type, const uint8_t *body, uint16_t length, uint32_t batch) {
  uint64_t key = 0, state = 0;
  if (type == HELLO_RESPONSE) {
    Serial.println("METRIC,api_hello_success,1"); pending_request = LIST_REQUEST; return;
  }
  if (type == LIST_SENSOR) saw_sensor_info = numeric_field(body, length, 2, key);
  else if (type == LIST_BINARY) saw_binary_info = numeric_field(body, length, 2, key);
  else if (type == LIST_SWITCH) {
    saw_switch_info = numeric_field(body, length, 2, key); switch_key = key;
  } else if (type == LIST_DONE) {
    Serial.printf("METRIC,api_list_entities_success,%u\n",
                  saw_sensor_info && saw_binary_info && saw_switch_info);
    pending_request = SUBSCRIBE_REQUEST; return;
  } else if (type == SENSOR_STATE) {
    if (!saw_initial_sensor) saw_initial_sensor = true; else { saw_live_sensor = true; live_sensor_batch = batch; }
  } else if (type == BINARY_STATE) {
    if (!saw_initial_binary) saw_initial_binary = true; else { saw_live_binary = true; live_binary_batch = batch; }
  } else if (type == SWITCH_STATE) {
    if (!saw_initial_switch) saw_initial_switch = true;
    else if (numeric_field(body, length, 2, state) && state) saw_switch_on = true;
  }
  if (saw_initial_sensor && saw_initial_binary && saw_initial_switch && switch_key && !saw_switch_on) {
    static bool sent = false;
    if (!sent) {
      sent = true;
      Serial.println("METRIC,api_initial_state_success,1");
      pending_request = SWITCH_COMMAND;
    }
  }
  if (saw_live_sensor && saw_live_binary && live_sensor_batch == live_binary_batch) saw_batch = true;
  if (saw_live_sensor && saw_live_binary && saw_switch_on) {
    Serial.println("METRIC,api_sensor_publication_success,1");
    Serial.println("METRIC,api_binary_sensor_publication_success,1");
    Serial.println("METRIC,api_switch_command_success,1");
    Serial.println("METRIC,api_switch_state_response_success,1");
    Serial.printf("METRIC,api_batch_dedup_success,%u\n", saw_batch);
    Serial.println("METRIC,api_reticulum_hardware_proof,1");
    saw_live_sensor = saw_live_binary = false;
  }
}

static void packet_received(const RNS::Bytes &payload, const RNS::Packet &) {
  ++packet_id;
  size_t offset = 0;
  while (offset + 4 <= payload.size()) {
    const uint16_t length = read_u16(payload.data() + offset);
    const uint16_t type = read_u16(payload.data() + offset + 2);
    offset += 4;
    if (offset + length > payload.size()) { Serial.println("METRIC,api_decode_failure,1"); return; }
    process_record(type, payload.data() + offset, length, packet_id);
    offset += length;
  }
  if (offset != payload.size()) Serial.println("METRIC,api_decode_failure,1");
}

void setup() {
  Serial.begin(115200); Serial.println(); Serial.printf("METRIC,cpu_freq_mhz,%u\n", ESP.getCpuFreqMHz());
  rns = RNS::Reticulum(); rns.start();
  local_identity = RNS::Identity(false);
  const bool restored = local_identity.load_private_key(RNS::Bytes(CONTROLLER_PRIVATE, 64),
                                                         RNS::Bytes(CONTROLLER_PUBLIC, 64));
  node_identity = RNS::Identity(false); node_identity.load_public_key(RNS::Bytes(NODE_PUBLIC, 64));
  const bool radio = espnow.configure(local_identity.get_public_key(), node_identity.get_public_key()) && espnow.start();
  RNS::Transport::register_interface(espnow.interface()); RNS::Transport::identity(local_identity);
  incoming = RNS::Destination(local_identity, RNS::Type::Destination::IN,
                              RNS::Type::Destination::SINGLE, "esphome", "api");
  outgoing = RNS::Destination(node_identity, RNS::Type::Destination::OUT,
                              RNS::Type::Destination::SINGLE, "esphome", "api");
  incoming.set_packet_callback(packet_received); incoming.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  Serial.printf("METRIC,controller_ready,%u\n", restored && radio);
  send_hello();
}

void loop() {
  espnow.poll();
  rns.loop();
  if (!proof_pending && pending_request) {
    const uint16_t request = pending_request;
    if (request == SWITCH_COMMAND) {
      uint8_t command[7] = {0x0d, uint8_t(switch_key), uint8_t(switch_key >> 8),
                            uint8_t(switch_key >> 16), uint8_t(switch_key >> 24), 0x10, 0x01};
      if (send_record(request, command, sizeof(command))) pending_request = 0;
    } else if (send_record(request)) {
      pending_request = 0;
    }
  }
  delay(1);
}
