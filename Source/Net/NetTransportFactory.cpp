#include "PCH.h"
#include "Net/NetTransportFactory.h"

// A precompiled header older than these flags would read them as 0 (off) without a word.
#if !defined( ME_SOCKETS ) || !defined( ME_PROCESSES )
#error "Dementia.h predates ME_SOCKETS / ME_PROCESSES: a stale precompiled header (rebuild PCH.h.gch)"
#endif

#if USING( ME_SOCKETS )
#include "Net/UdpTransport.h"
#endif


bool NetTransports::IsAvailable()
{
#if USING( ME_SOCKETS )
    return true;
#else
    return false;
#endif
}


const char* NetTransports::GetUnavailableReason()
{
#if USING( ME_SOCKETS )
    return "";
#else
    return "this build has no network sockets (its target lacks HasSockets, as the Lean flavor does)";
#endif
}


NetTransports::OpenResult NetTransports::Open( uint16_t InPort, const std::string& InBindAddress )
{
    OpenResult result;
#if USING( ME_SOCKETS )
    auto udp = std::make_unique<UdpTransport>( InPort, InBindAddress );
    if( !udp->IsOpen() )
    {
        result.Error = "the UDP socket didn't open: " + udp->GetError();
        return result;
    }
    result.Transport = std::move( udp );
#else
    ( void )InPort;
    ( void )InBindAddress;
    result.Error = GetUnavailableReason();
#endif
    return result;
}


NetAddress NetTransports::Resolve( const std::string& InHostAndPort )
{
#if USING( ME_SOCKETS )
    return UdpTransport::Resolve( InHostAndPort );
#else
    ( void )InHostAndPort;
    return 0;
#endif
}


std::string NetTransports::ToString( NetAddress InAddress )
{
#if USING( ME_SOCKETS )
    return UdpTransport::ToString( InAddress );
#else
    return std::to_string( InAddress );
#endif
}


uint16_t NetTransports::GetPort( NetAddress InAddress )
{
#if USING( ME_SOCKETS )
    return static_cast<uint16_t>( InAddress & 0xFFFF );
#else
    ( void )InAddress;
    return 0;
#endif
}
