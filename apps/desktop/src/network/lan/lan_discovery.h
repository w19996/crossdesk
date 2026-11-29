#ifndef _LAN_DISCOVERY_H_
#define _LAN_DISCOVERY_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "lan_identity.h"

namespace asio { class io_context; }

namespace crossdesk::lan {
// Each entry contains one device's observed endpoints, preferred address first.
using DiscoveredDevices = std::vector<std::vector<std::string>>;

// Refresh and poll on the same thread. Sockets use nonblocking I/O.
class Discovery {
 public:
  explicit Discovery(asio::io_context& io);
  ~Discovery();

  // Keys are the active TCP bind addresses, with their actual bound ports.
  void Refresh(const std::vector<Interface>& interfaces,
               const std::map<std::string, unsigned>& listeners);
  DiscoveredDevices Poll();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace crossdesk::lan

#endif
