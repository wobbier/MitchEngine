#include "PCH.h"
#include <doctest/doctest.h>
#include "Net/NetTransportFactory.h"
#include <chrono>
#include <string>
#include <thread>
#include <vector>

// WEB-18: sessions open the build's transport through NetTransports. With sockets it is UDP; a build
// without them (the Lean flavor) has none, and says so instead of failing to link.
#if USING( ME_SOCKETS )
TEST_CASE( "Net: the transport factory opens UDP transports that trade datagrams" )
{
    REQUIRE( NetTransports::IsAvailable() );
    CHECK( std::string( NetTransports::GetUnavailableReason() ).empty() );

    NetTransports::OpenResult a = NetTransports::Open( 0, "127.0.0.1" );
    NetTransports::OpenResult b = NetTransports::Open( 0, "127.0.0.1" );
    REQUIRE( a.Transport );
    REQUIRE( b.Transport );
    CHECK( a.Error.empty() );
    const uint16_t portA = NetTransports::GetPort( a.Transport->GetAddress() );
    CHECK( portA != 0 );
    CHECK( NetTransports::Resolve( "127.0.0.1:" + std::to_string( portA ) ) == a.Transport->GetAddress() );
    CHECK( NetTransports::ToString( a.Transport->GetAddress() ) == "127.0.0.1:" + std::to_string( portA ) );
    CHECK( NetTransports::Resolve( "nonsense" ) == 0 );

    const std::vector<uint8_t> hello = { 4, 5, 6 };
    a.Transport->Send( b.Transport->GetAddress(), hello.data(), hello.size() );
    NetPacket packet;
    bool received = false;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
    while( !received && std::chrono::steady_clock::now() < end )
    {
        received = b.Transport->Receive( packet );
        if( !received )
        {
            std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
        }
    }
    REQUIRE( received );
    CHECK( packet.From == a.Transport->GetAddress() );
    CHECK( packet.Data == hello );

    // A taken port: no transport, and the reason.
    NetTransports::OpenResult taken = NetTransports::Open( NetTransports::GetPort( b.Transport->GetAddress() ), "127.0.0.1" );
    CHECK_FALSE( taken.Transport );
    CHECK_FALSE( taken.Error.empty() );
}
#else
TEST_CASE( "Net: a build without sockets opens no transport and says why" )
{
    CHECK_FALSE( NetTransports::IsAvailable() );
    const std::string reason = NetTransports::GetUnavailableReason();
    CHECK( reason.find( "no network sockets" ) != std::string::npos );

    NetTransports::OpenResult opened = NetTransports::Open( 0, "127.0.0.1" );
    CHECK_FALSE( opened.Transport );
    CHECK( opened.Error == reason );
    CHECK( NetTransports::Resolve( "127.0.0.1:7777" ) == 0 );
}
#endif
