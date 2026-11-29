#include "lan_discovery.h"

#include <asio/io_context.hpp>
#include <asio/ip/multicast.hpp>
#include <asio/ip/network_v4.hpp>
#include <asio/ip/network_v6.hpp>
#include <asio/ip/udp.hpp>
#include <asio/ip/v6_only.hpp>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <optional>
#include <set>

namespace crossdesk::lan {
namespace {
using Address = asio::ip::address;
using Udp = asio::ip::udp;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// Version 2 appends a random, temporary instance ID to the version and port.
// The address always comes from the sender, never from the payload.
using InstanceId = std::array<unsigned char, 16>;
constexpr std::array<unsigned char, 5> kMarker{'C', 'D', 'L', 'A', 'N'};
constexpr size_t kVersionOffset = kMarker.size();
constexpr size_t kPortOffset = kVersionOffset + 1;
constexpr size_t kLegacySize = kPortOffset + 2;
constexpr size_t kPacketSize = kLegacySize + InstanceId{}.size();
constexpr unsigned short kDiscoveryPort = 52889;
constexpr auto kPeerLifetime = 7s;
constexpr size_t kMaxPeers = 128;
const auto kGroupV4 = asio::ip::make_address_v4("239.255.52.89");
const auto kGroupV6 = asio::ip::make_address_v6("ff12::4352:4f53:5344");

struct Link {
  Address address;
  unsigned index;
  unsigned prefix;

  bool Contains(const Address& remote) const {
    if (address.is_v4() != remote.is_v4()) return false;
    if (remote.is_v4()) {
      if (!prefix || prefix > 32) return false;
      const auto local_net = asio::ip::make_network_v4(address.to_v4(), prefix);
      const auto remote_net = asio::ip::make_network_v4(remote.to_v4(), prefix);
      return local_net.network() == remote_net.network() &&
             (prefix >= 31 || remote.to_v4() != local_net.broadcast());
    }
    auto ip = remote.to_v6();
    if (ip.is_link_local()) return index && ip.scope_id() == index;
    if (!prefix || prefix > 128 || address.to_v6().is_link_local()) return false;
    return asio::ip::make_network_v6(address.to_v6(), prefix).network() ==
           asio::ip::make_network_v6(ip, prefix).network();
  }
};

std::string NumericAddress(const Address& address) {
  if (address.is_v4()) return address.to_string();
  auto ip = address.to_v6();
  const auto index = ip.scope_id();
  ip.scope_id(0);
  return index ? ip.to_string() + "%" + std::to_string(index) : ip.to_string();
}

bool Usable(const Address& ip) {
  return !ip.is_unspecified() && !ip.is_loopback() && !ip.is_multicast() &&
         !(ip.is_v4() && ip.to_v4() == asio::ip::address_v4::broadcast()) &&
         !(ip.is_v6() && ip.to_v6().is_v4_mapped());
}

unsigned ActivePort(const std::map<std::string, unsigned>& listeners,
                    const Address& local) {
  if (const auto it = listeners.find(NumericAddress(local)); it != listeners.end())
    return it->second;
  if (const auto it = listeners.find(kAllInterfaces); it != listeners.end())
    return it->second;
  if (local.is_v4())
    if (const auto it = listeners.find("0.0.0.0"); it != listeners.end())
      return it->second;
  return 0;
}

void Advertise(asio::io_context& io, const Link& link, unsigned port,
               const std::optional<InstanceId>& instance) {
  asio::error_code error;
  Udp::socket socket(io);
  const Udp::endpoint local(link.address, 0);
  socket.open(local.protocol(), error);
  if (error) return;
  socket.bind(local, error);
  if (error) return;
  socket.non_blocking(true, error);
  if (error) return;
  socket.set_option(asio::ip::multicast::hops(1), error);
  if (error) return;

  Address group;
  if (link.address.is_v4()) {
    socket.set_option(
        asio::ip::multicast::outbound_interface(link.address.to_v4()), error);
    group = kGroupV4;
  } else {
    socket.set_option(asio::ip::multicast::outbound_interface(link.index), error);
    auto scoped = kGroupV6;
    scoped.scope_id(link.index);
    group = scoped;
  }
  if (error) return;
  const Udp::endpoint destination(group, kDiscoveryPort);
  std::array<unsigned char, kPacketSize> packet{};
  std::copy(kMarker.begin(), kMarker.end(), packet.begin());
  packet[kPortOffset] = static_cast<unsigned char>(port >> 8);
  packet[kPortOffset + 1] = static_cast<unsigned char>(port);
  if (instance) {
    packet[kVersionOffset] = 2;
    std::copy(instance->begin(), instance->end(), packet.begin() + kLegacySize);
    socket.send_to(asio::buffer(packet), destination, 0, error);
  }
  // Older receivers still discover these hosts using the original packet.
  packet[kVersionOffset] = 1;
  socket.send_to(asio::buffer(packet.data(), kLegacySize), destination, 0, error);
}

// Keep memberships in sync with active links, and retry failed joins on the
// next refresh. No discovery socket is needed for an unavailable family.
template <typename InterfaceAddress, typename Group>
void Join(Udp::socket& socket, Udp protocol,
          std::set<InterfaceAddress>& joined,
          const std::set<InterfaceAddress>& desired, const Group& group) {
  asio::error_code error;
  if (desired.empty()) {
    socket.close(error);
    joined.clear();
    return;
  }
  if (!socket.is_open()) {
    socket.open(protocol, error);
    if (!error && protocol == Udp::v6())
      socket.set_option(asio::ip::v6_only(true), error);
    if (!error) socket.set_option(asio::socket_base::reuse_address(true), error);
    if (!error) socket.bind(Udp::endpoint(protocol, kDiscoveryPort), error);
    if (!error) socket.non_blocking(true, error);
    if (error) {
      socket.close(error);
      return;
    }
  }
  for (auto it = joined.begin(); it != joined.end();) {
    if (desired.count(*it)) {
      ++it;
    } else {
      socket.set_option(asio::ip::multicast::leave_group(group, *it), error);
      it = joined.erase(it);
    }
  }
  for (const auto& iface : desired) {
    if (joined.count(iface)) continue;
    socket.set_option(asio::ip::multicast::join_group(group, iface), error);
    if (!error) joined.insert(iface);
  }
}
}  // namespace

struct Discovery::Impl {
  explicit Impl(asio::io_context& io) : io(io), ipv4(io), ipv6(io) {}

  asio::io_context& io;
  Udp::socket ipv4, ipv6;
  std::set<asio::ip::address_v4> joined_v4;
  std::set<unsigned> joined_v6;
  std::vector<Link> links;
  std::optional<InstanceId> advertised_instance;
  struct Peer {
    unsigned port;
    Clock::time_point seen;
    std::optional<InstanceId> instance;
  };
  std::map<Address, Peer> peers;

  bool OnLink(const Address& sender) const {
    return Usable(sender) &&
           std::none_of(links.begin(), links.end(), [&](const auto& link) {
             return link.address == sender;
           }) &&
           std::any_of(links.begin(), links.end(), [&](const auto& link) {
             return link.Contains(sender);
           });
  }

  void Receive(Udp::socket& socket, Clock::time_point now) {
    if (!socket.is_open()) return;
    // The extra byte distinguishes an oversized datagram on systems that
    // silently truncate. Bound the work per poll even on a busy socket.
    std::array<unsigned char, kPacketSize + 1> packet{};
    for (unsigned i = 0; i < kMaxPeers; ++i) {
      Udp::endpoint sender;
      asio::error_code error;
      const auto size = socket.receive_from(asio::buffer(packet), sender, 0, error);
      if (error == asio::error::message_size) continue;
      if (error) break;
      const auto version = packet[kVersionOffset];
      if (!((version == 1 && size == kLegacySize) ||
            (version == 2 && size == kPacketSize)) ||
          !std::equal(kMarker.begin(), kMarker.end(), packet.begin()))
        continue;
      const unsigned port =
          (static_cast<unsigned>(packet[kPortOffset]) << 8) | packet[kPortOffset + 1];
      const auto address = sender.address();
      if (!port || !OnLink(address)) continue;
      const auto existing = peers.find(address);
      if (existing == peers.end() && peers.size() >= kMaxPeers) continue;
      // A compatibility packet must not replace a current version 2 record.
      if (version == 1 && existing != peers.end() && existing->second.instance)
        continue;
      Peer peer{port, now, std::nullopt};
      if (version == 2) {
        auto& instance = peer.instance.emplace();
        std::copy_n(packet.begin() + kLegacySize, instance.size(), instance.begin());
      }
      peers.insert_or_assign(address, peer);
    }
  }
};

Discovery::Discovery(asio::io_context& io) : impl_(std::make_unique<Impl>(io)) {}
Discovery::~Discovery() = default;

void Discovery::Refresh(const std::vector<Interface>& interfaces,
                        const std::map<std::string, unsigned>& listeners) {
  auto& state = *impl_;
  state.links.clear();
  std::set<asio::ip::address_v4> desired_v4;
  std::set<unsigned> desired_v6;
  for (const auto& iface : interfaces) {
    asio::error_code error;
    const auto ip = asio::ip::make_address(iface.address, error);
    if (error || !Usable(ip)) continue;
    if (ip.is_v4())
      desired_v4.insert(ip.to_v4());
    else if (iface.ipv6_index)
      desired_v6.insert(iface.ipv6_index);
    else
      continue;
    state.links.push_back({ip, iface.ipv6_index, iface.prefix_length});
  }
  Join(state.ipv4, Udp::v4(), state.joined_v4, desired_v4, kGroupV4);
  Join(state.ipv6, Udp::v6(), state.joined_v6, desired_v6, kGroupV6);
  if (!listeners.empty() && !state.advertised_instance) {
    InstanceId instance{};
    if (RAND_bytes(instance.data(), instance.size()) == 1)
      state.advertised_instance = instance;
  }
  for (const auto& link : state.links) {
    const auto port = ActivePort(listeners, link.address);
    if (port) Advertise(state.io, link, port, state.advertised_instance);
  }
}

DiscoveredDevices Discovery::Poll() {
  auto& state = *impl_;
  const auto now = Clock::now();
  for (auto it = state.peers.begin(); it != state.peers.end();) {
    if (now - it->second.seen >= kPeerLifetime || !state.OnLink(it->first))
      it = state.peers.erase(it);
    else
      ++it;
  }
  state.Receive(state.ipv4, now);
  state.Receive(state.ipv6, now);
  DiscoveredDevices devices;
  devices.reserve(state.peers.size());
  std::map<InstanceId, size_t> indices;
  // Address order puts IPv4 first. Keep other addresses in the cache so
  // another address can take its place when the preferred one expires.
  for (const auto& [address, peer] : state.peers) {
    auto endpoint = FormatEndpoint(NumericAddress(address), peer.port);
    if (peer.instance) {
      const auto [entry, inserted] = indices.emplace(*peer.instance, devices.size());
      if (!inserted) {
        devices[entry->second].push_back(std::move(endpoint));
        continue;
      }
    }
    devices.emplace_back();
    devices.back().push_back(std::move(endpoint));
  }
  return devices;
}
}  // namespace crossdesk::lan
