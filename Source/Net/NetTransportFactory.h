#pragma once
#include "Net/NetTransport.h"
#include <cstdint>
#include <memory>
#include <string>

// The build's network transport (WEB-18). Code that opens a session asks here instead of naming a
// transport class, so a build without sockets (ME_SOCKETS off: the Lean flavor) compiles and links
// without the UDP transport, and another platform's transport (a browser's) has one place to go.
// Today the only transport is UdpTransport; the in-process loopback stays direct (tests, PIE).
namespace NetTransports
{
    // Whether this build can open a transport at all.
    bool IsAvailable();
    // Why it can't, for error messages; "" when IsAvailable.
    const char* GetUnavailableReason();

    struct OpenResult
    {
        // Null when the transport didn't open; Error says why.
        std::unique_ptr<INetTransport> Transport;
        std::string Error;
    };

    // Opens a transport bound to InPort (0 = any free port) on InBindAddress ("" = every interface).
    OpenResult Open( uint16_t InPort, const std::string& InBindAddress = "" );

    // "host:port" to an address the transport can send to; 0 when it doesn't resolve (or the build
    // has no transport).
    NetAddress Resolve( const std::string& InHostAndPort );
    // An address from Resolve or GetAddress as "host:port".
    std::string ToString( NetAddress InAddress );
    // The port of an address from Resolve or GetAddress (the port a host with InPort 0 got).
    uint16_t GetPort( NetAddress InAddress );
}
