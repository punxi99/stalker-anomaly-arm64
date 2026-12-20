// M2 reference packet dump tool (macOS port, engine-free).
//
// Serializes chosen protocol-37 messages with synthetic but deterministic data and prints a
// hexdump (plus one flat hex line per packet) — the reference for a byte-for-byte comparison
// against a real Windows host of build b73 (docs/m2-reference-packets.md).
//
// Uses only the portable wire layer (coop_wire / coop_protocol / coop_content_rules). Chat, Bye,
// PeerList and PlayerState have no single write() of their own in the core (Chat/Bye/PeerList are
// assembled in Session, the PlayerState State struct lives in xrGame), so the tool reproduces
// their wire form field by field from the engine sources; every such place is marked REPLICA and
// names the engine lines it copies.
//
// Build (no CMake target by design — see docs/m2-reference-packets.md):
//   clang++ -std=c++17 -Wall -Wextra -arch arm64 \
//     -I apple/src/xrCoop \
//     apple/src/xrCoop/tests/packet_dump_main.cpp \
//     apple/src/xrCoop/coop_wire.cpp \
//     apple/src/xrCoop/coop_protocol.cpp \
//     apple/src/xrCoop/coop_content_rules.cpp \
//     -o /tmp/packet_dump
//
// Run: /tmp/packet_dump hello welcome chat chat_relay bye peerlist playerstate
//      joinrequest onlinesetcomplete
#include "coop_ids.h"
#include "coop_instrument.h"
#include "coop_protocol.h"
#include "coop_wire.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

using coop::Writer;

// ---- compile-time endianness/width invariants of the wire layer (checked on every build) ----
static_assert(sizeof(float) == 4, "wire f32 is a 32-bit IEEE-754 float");
static_assert(sizeof(uint16_t) == 2 && sizeof(uint32_t) == 4 && sizeof(uint64_t) == 8, "fixed widths");
static_assert(std::is_same<std::underlying_type<coop::Msg>::type, uint16_t>::value,
	"Msg must stay uint16_t on the wire");
static_assert(std::is_same<std::underlying_type<coop::Lane>::type, uint8_t>::value,
	"Lane must stay uint8_t");
static_assert(std::is_same<std::underlying_type<coop::SessionMode>::type, uint8_t>::value,
	"SessionMode must stay uint8_t");
static_assert(std::is_same<std::underlying_type<coop::RejectReason>::type, uint8_t>::value,
	"RejectReason must stay uint8_t");
static_assert(coop::kHelloTokenSize == 16, "Hello token is 16 raw bytes on the wire");

// Every packet: u16 type little-endian first (Session::dispatch reads exactly these two bytes,
// coop_session.cpp:868), then the message body the Writer accumulated.
static std::vector<uint8_t> packet(uint16_t type, const Writer& w)
{
	std::vector<uint8_t> out;
	out.push_back(uint8_t(type & 0xFF));
	out.push_back(uint8_t(type >> 8));
	out.insert(out.end(), w.ptr(), w.ptr() + w.size());
	return out;
}

static void hexdump(const char* name, const std::vector<uint8_t>& p)
{
	std::printf("=== %s (%zu bytes) ===\n", name, p.size());
	for (size_t i = 0; i < p.size(); i += 16)
	{
		std::printf("%04zx  ", i);
		for (size_t j = 0; j < 16; ++j)
		{
			if (i + j < p.size())
				std::printf("%02x ", p[i + j]);
			else
				std::printf("   ");
			if (j == 7)
				std::printf(" ");
		}
		std::printf(" ");
		for (size_t j = 0; j < 16 && i + j < p.size(); ++j)
		{
			const uint8_t c = p[i + j];
			std::printf("%c", c >= 0x20 && c < 0x7F ? char(c) : '.');
		}
		std::printf("\n");
	}
	std::printf("flat:");
	for (const uint8_t b : p)
		std::printf(" %02x", b);
	std::printf("\n\n");
}

// ---- synthetic data (the same on every run; marked synthetic in the doc) ----
static const char* kBuildId = "b73";
static const char* kNick = "Stalker_Mac";
static const char* kHostNick = "Host_Win";
static const char* kChatText = "privet iz Mac";
static const char* kByeReason = "leaving";
static const char* kLeftReason = "timeout";
static const uint8_t kKey[16] = {0xA0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
	0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F};

static std::vector<uint8_t> dump_hello()
{
	// HelloMsg::write, coop_protocol.cpp:549-559:
	// u32 protocol, str build_id, u64 content_fp, bytes key[16], str nick, u8 role, bytes token[16],
	// ContentRules rules (varu |local|, strings, varu |check|, strings).
	coop::HelloMsg m;
	m.protocol = coop::kProtocolVersion;
	m.build_id = kBuildId;
	m.content_fp = 0x1122334455667788ull; // synthetic fingerprint
	std::memcpy(m.key.data(), kKey, sizeof(kKey));
	m.nick = kNick;
	m.role = coop::kHelloRolePlayer;
	// token stays zeroed for a player
	Writer w;
	m.write(w);
	return packet(uint16_t(coop::Msg::Hello), w);
}

static std::vector<uint8_t> dump_welcome()
{
	// WelcomeMsg::write, coop_protocol.cpp:589-598:
	// u32 slot, u64 session_token, str host_nick, u32 max_players, u32 world_epoch, u8 flags,
	// u8 mode (SessionMode).
	coop::WelcomeMsg m;
	m.slot = 1; // the joined client's own peer slot
	m.session_token = 0xDEADBEEFCAFEF00Dull; // synthetic
	m.host_nick = kHostNick;
	m.max_players = 8;
	m.world_epoch = 42; // synthetic
	m.flags = coop::WelcomeMsg::HostSeatPlays;
	m.mode = coop::SessionMode::Coop;
	Writer w;
	m.write(w);
	return packet(uint16_t(coop::Msg::Welcome), w);
}

static std::vector<uint8_t> dump_chat()
{
	// Client -> host form: the body is str text only (Session::send_chat, coop_session.cpp:3062-3066:
	// w.str(t)). The host prepends the sender's slot when it relays (dump_chat_relay).
	Writer w;
	w.str(kChatText);
	return packet(uint16_t(coop::Msg::Chat), w);
}

static std::vector<uint8_t> dump_chat_relay()
{
	// Host -> others form: u32 from, str text (handle_chat relay, coop_session.cpp:1960-1966).
	Writer w;
	w.u32(1); // sender's peer slot (synthetic)
	w.str(kChatText);
	return packet(uint16_t(coop::Msg::Chat), w);
}

static std::vector<uint8_t> dump_bye()
{
	// Either side: the body is str reason (graceful_close, coop_session.cpp:2365-2378;
	// handle_bye reads r.str(), coop_session.cpp:1741).
	Writer w;
	w.str(kByeReason);
	return packet(uint16_t(coop::Msg::Bye), w);
}

static std::vector<uint8_t> dump_peerlist()
{
	// REPLICA of the PeerList assembly (host -> all): varu n, n x PeerListEntry::write
	// (coop_protocol.cpp:621-627: u32 slot, str nick, u32 key_hash, u8 flags), then varu d,
	// d x {u32 slot, str reason} of who left (message contract, coop_protocol.h:409).
	Writer w;
	w.varu(2);
	{
		coop::PeerListEntry e;
		e.slot = 0; // the host seat
		e.nick = kHostNick;
		e.key_hash = 0x12345678u; // synthetic
		e.flags = 0;
		e.write(w);
	}
	{
		coop::PeerListEntry e;
		e.slot = 1;
		e.nick = kNick;
		e.key_hash = 0x9ABCDEF0u; // synthetic
		e.flags = 0;
		e.write(w);
	}
	w.varu(1);
	w.u32(3); // a peer that left
	w.str(kLeftReason);
	return packet(uint16_t(coop::Msg::PeerList), w);
}

static std::vector<uint8_t> dump_playerstate()
{
	// REPLICA of the client -> host movement snapshot (owner form, 20 Hz, Lane::Unreliable):
	// u16 avatar claimed by the client (the host ignores it, coop_players.cpp:148), then
	// players::State::write, coop_players.cpp:227-242:
	// u32 time_ms, vec3 pos, vec3 vel, angle16 body_yaw, angle16 torso_yaw,
	// angle16 normalize(torso_pitch), u16 (mstate & 0xffff), u32 legs, u32 torso, u32 head,
	// u8 active_slot, u16 active_item, instrument::State::write (coop_instrument.h:34-37:
	// u8 kind, u8 phase, u8 track, u32 serial, u32 age_ms, u32 phase_ms, u32 duration_ms).
	// put_vec is Writer::vec3 = 3 x f32 (coop_wire_vec.h:8-12). The yaw/pitch values below are
	// already normalized as angle_normalize does before write.
	Writer w;
	w.u16(0x0102); // avatar id in host numbering (synthetic)
	w.u32(1000); // sender clock ms (synthetic)
	const float pos[3] = {1.5f, 0.0f, -2.25f}; // synthetic, metres
	const float vel[3] = {0.0f, 0.0f, 3.5f}; // synthetic, m/s
	w.vec3(pos);
	w.vec3(vel);
	w.angle16(1.5707964f); // body_yaw ~ pi/2
	w.angle16(0.0f); // torso_yaw
	w.angle16(0.2617994f); // torso_pitch ~ 15 deg down
	w.u16(uint16_t(0x0001)); // mstate low 16 bits (synthetic: moving forward)
	w.u32(100); // legs motion id (synthetic)
	w.u32(200); // torso motion id (synthetic)
	w.u32(300); // head motion id (synthetic)
	w.u8(1); // active slot (synthetic)
	w.u16(0x0ABC); // active item, host numbering (synthetic)
	// instrument::State all zero (no instrument played): kind=phase=track=0, u32 x4 = 0
	coop::instrument::State inst;
	inst.write(w);
	return packet(uint16_t(coop::Msg::PlayerState), w);
}

static std::vector<uint8_t> dump_joinrequest()
{
	// JoinRequest carries an empty body: client_join sends Session::send(..., Writer())
	// (coop_join.cpp:593/1014). The packet is the type header alone.
	Writer w;
	return packet(uint16_t(coop::Msg::JoinRequest), w);
}

static std::vector<uint8_t> dump_onlinesetcomplete()
{
	// OnlineSetCompleteMsg::write, coop_protocol.cpp:15-26:
	// u32 epoch, u16 level, u32 count, count x u16 id.
	coop::OnlineSetCompleteMsg m;
	m.epoch = 7; // synthetic world epoch
	m.level = 1; // game graph level id (synthetic)
	m.ids = {0x0010, 0x0011, 0x0012}; // ids in authority numbering (synthetic)
	Writer w;
	if (!m.write(w))
		return {};
	return packet(uint16_t(coop::Msg::OnlineSetComplete), w);
}

struct Entry
{
	const char* name;
	std::vector<uint8_t> (*make)();
};

static const Entry kEntries[] = {
	{"hello", dump_hello},
	{"welcome", dump_welcome},
	{"chat", dump_chat},
	{"chat_relay", dump_chat_relay},
	{"bye", dump_bye},
	{"peerlist", dump_peerlist},
	{"playerstate", dump_playerstate},
	{"joinrequest", dump_joinrequest},
	{"onlinesetcomplete", dump_onlinesetcomplete},
};

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::printf("usage: packet_dump <message> [message...]\nmessages:");
		for (const Entry& e : kEntries)
			std::printf(" %s", e.name);
		std::printf("\n");
		return 1;
	}
	for (int i = 1; i < argc; ++i)
	{
		bool found = false;
		for (const Entry& e : kEntries)
		{
			if (std::strcmp(argv[i], e.name) == 0)
			{
				hexdump(e.name, e.make());
				found = true;
				break;
			}
		}
		if (!found)
		{
			std::printf("unknown message '%s'\n", argv[i]);
			return 1;
		}
	}
	return 0;
}
