#pragma once

#include "ipc/ipc_server.hpp"

namespace dms::network {

class NetworkManager;

/// Handles extended network.* IPC methods (connectivity, hotspot config, connection editor,
/// cellular, wireguard, eapconfig, vpn config/import). Returns true if req.method was handled.
bool handleExtendedNetworkRequest(
    ipc::ConnWriter& conn,
    const ipc::Request& req,
    NetworkManager& manager);

}  // namespace dms::network
