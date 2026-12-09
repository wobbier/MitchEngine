#include <doctest/doctest.h>
#include "Engine/SaveGames.h"
#include "JSON.h"
#include "Net/BitStream.h"
#include "Net/NetSession.h"
#include "Net/NetVersion.h"
#include "VFS/Pak.h"
#include "VFS/VFS.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// WEB-19: the exact bytes of formats that cross a machine boundary (a pak, a save, the network
// handshake). They pass natively today and must pass unchanged on wasm32, where size_t and
// pointers are 32-bit: a format that silently followed the native word size would fail here.
// The expected bytes were derived independently of the engine (see Docs/VFS.md, Save-Games.md and
// Networking.md for the layouts); when a format changes on purpose, bump its version and update
// the bytes here in the same change.

namespace FormatGoldenTest
{
    std::vector<uint8_t> ReadFile( const std::filesystem::path& InPath )
    {
        std::ifstream stream( InPath, std::ios::binary );
        return std::vector<uint8_t>( std::istreambuf_iterator<char>( stream ), std::istreambuf_iterator<char>() );
    }

    std::string ReadText( const std::filesystem::path& InPath )
    {
        const std::vector<uint8_t> bytes = ReadFile( InPath );
        return std::string( bytes.begin(), bytes.end() );
    }
}


// The pak header is written as a raw struct: its layout must not depend on the target.
static_assert( sizeof( Mpak::Header ) == 24, "Mpak::Header is on disk: 4 magic, u32 version, u64 table offset, u64 entry count" );
static_assert( offsetof( Mpak::Header, Version ) == 4 );
static_assert( offsetof( Mpak::Header, TableOffset ) == 8 );
static_assert( offsetof( Mpak::Header, EntryCount ) == 16 );


TEST_CASE( "Format golden bytes: an .mpak's header, blobs and table" )
{
    const std::filesystem::path directory = std::filesystem::absolute( ".tmp/Tests/FormatGolden" );
    std::filesystem::remove_all( directory );
    const std::string pakPath = ( directory / "golden.mpak" ).generic_string();

    const std::string hi = "hi";
    REQUIRE( Mpak::Write( pakPath, [&]( const Mpak::EntrySink& InSink ) {
        InSink( "Assets/a.txt", hi.data(), hi.size() );
        InSink( "/Assets/e.dat", nullptr, 0 );
    } ) );

    const std::vector<uint8_t> expected = {
        // Header: "MPAK", version 1, table at 26, 2 entries (little-endian).
        0x4D, 0x50, 0x41, 0x4B, 0x01, 0x00, 0x00, 0x00, 0x1A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        // Blobs.
        0x68, 0x69,
        // Table: u16 path length, path, u64 offset, u64 size.
        0x0C, 0x00, 0x41, 0x73, 0x73, 0x65, 0x74, 0x73, 0x2F, 0x61, 0x2E, 0x74, 0x78, 0x74,
        0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x0C, 0x00, 0x41, 0x73, 0x73, 0x65, 0x74, 0x73, 0x2F, 0x65, 0x2E, 0x64, 0x61, 0x74,
        0x1A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    CHECK( FormatGoldenTest::ReadFile( pakPath ) == expected );

    SharedPtr<PakMount> mount = PakMount::Open( pakPath );
    REQUIRE( mount != nullptr );
    CHECK( mount->GetEntryCount() == 2 );
    std::string text;
    CHECK( mount->ReadText( "Assets/a.txt", text ) );
    CHECK( text == hi );
    mount = nullptr;
    std::filesystem::remove_all( directory );
}


TEST_CASE( "Format golden bytes: a save slot's Save.json and Meta.json" )
{
    const std::string slot = "user://FormatGoldenTests/slot";
    const std::filesystem::path physical = VFS::Get().Resolve( slot ).PhysicalPath;
    std::filesystem::remove_all( physical.parent_path() );

    const json meta = { { "Name", "Slot" }, { "Playtime", 1.5 } };
    const json world = { { "Version", 2 }, { "Entities", json::array() } };
    REQUIRE( SaveGames::WriteSlot( slot, meta, world ) );

    REQUIRE( SaveGames::kVersion == 1 );
    CHECK( FormatGoldenTest::ReadText( physical / "Save.json" )
        == R"({"Meta":{"Name":"Slot","Playtime":1.5,"Version":1},"Version":1,"World":{"Entities":[],"Version":2}})" );
    CHECK( FormatGoldenTest::ReadText( physical / "Meta.json" ) == "{\n    \"Name\": \"Slot\",\n    \"Playtime\": 1.5,\n    \"Version\": 1\n}" );
    std::filesystem::remove_all( physical.parent_path() );
}


TEST_CASE( "Format golden bytes: the handshake hashes and the Hello message" )
{
    // FNV-1a 64, the same on every platform.
    CHECK( NetVersion::Hash( "" ) == 0xCBF29CE484222325ull );
    CHECK( NetVersion::Hash( "abc" ) == 0xE71FA2190541574Bull );

    // NetCore::MakeVersion's recipes, with fixed inputs. Protocol 11 is spelled out so a protocol
    // bump doesn't move these bytes; the layout is what's pinned.
    NetVersion version;
    version.Protocol = 11;
    version.Build = NetVersion::Hash( "MyGame\n1.0.0", NetVersion::Hash( uint64_t( 11 ), 0xCBF29CE484222325ull ) );
    version.ScriptSchema = NetVersion::Hash( "move,jump", NetVersion::Hash( "" ) );
    version.SetMods( { "b@2.0.0", "a@1.0.0" } );
    uint64_t scene = NetVersion::Hash( "" );
    for( const uint64_t guid : { uint64_t( 0x10 ), uint64_t( 0x20 ) } )
    {
        scene = NetVersion::Hash( guid, scene );
    }
    version.Scene = scene;

    CHECK( version.Build == 0x41E297184C4A835Bull );
    CHECK( version.ScriptSchema == 0xB819F111C3802F34ull );
    CHECK( version.ModSet == 0x021F01A907EAB8CDull );
    CHECK( version.Scene == 0x575A5D5BF03A2C95ull );

    // What NetClient::Connect sends.
    BitWriter hello;
    hello.WriteBits( NetMessage::Hello, 8 );
    version.Write( hello );
    const std::vector<uint8_t> expected = {
        0x01,                                               // Hello
        0x0B, 0x00, 0x00, 0x00,                             // protocol
        0x5B, 0x83, 0x4A, 0x4C, 0x18, 0x97, 0xE2, 0x41,     // build (low u32, high u32)
        0x34, 0x2F, 0x80, 0xC3, 0x11, 0xF1, 0x19, 0xB8,     // script schema
        0xCD, 0xB8, 0xEA, 0x07, 0xA9, 0x01, 0x1F, 0x02,     // mod set
        0x95, 0x2C, 0x3A, 0xF0, 0x5B, 0x5D, 0x5A, 0x57,     // scene
        0x02,                                               // mod count (VarUInt)
        0x07, 0x61, 0x40, 0x31, 0x2E, 0x30, 0x2E, 0x30,     // "a@1.0.0"
        0x07, 0x62, 0x40, 0x32, 0x2E, 0x30, 0x2E, 0x30,     // "b@2.0.0"
    };
    CHECK( hello.GetBytes() == expected );

    BitReader reader( hello.GetBytes() );
    CHECK( reader.ReadBits( 8 ) == NetMessage::Hello );
    const NetVersion back = NetVersion::Read( reader );
    CHECK( !reader.IsOverflowed() );
    CHECK( back == version );
    CHECK( back.Mods == version.Mods );
}
