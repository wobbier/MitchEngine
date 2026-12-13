#include <doctest/doctest.h>

#include "Graphics/Material.h"
#include "Graphics/MaterialRevision.h"
#include "Graphics/Texture.h"
#include "Materials/FoliageMaterial.h"
#include "Materials/ShaderGraphMaterial.h"
#include "Materials/StandardMaterial.h"
#include <functional>
#include <string>
#include <vector>

// ME-399: a material's revision moves with every change a retained mesh command takes from it
// (RenderCore skips re-reading materials while no revision moved), and only with real changes.

namespace MaterialRevisionTest
{
    struct Edit
    {
        const char* Name;
        std::function<void( StandardMaterial& )> Apply;
    };

    // Every StandardMaterial setter, each to a value that differs from the default.
    std::vector<Edit> StandardEdits()
    {
        return {
            { "SetRenderMode", []( StandardMaterial& m ) { m.SetRenderMode( Moonlight::RenderingMode::Transparent ); } },
            { "SetDiffuseColor", []( StandardMaterial& m ) { m.SetDiffuseColor( Vector3( 0.2f, 0.3f, 0.4f ) ); } },
            { "SetTiling", []( StandardMaterial& m ) { m.SetTiling( Vector2( 2.f, -1.f ) ); } },
            { "SetOffset", []( StandardMaterial& m ) { m.SetOffset( Vector2( 0.f, 1.f ) ); } },
            { "SetFaceMode", []( StandardMaterial& m ) { m.SetFaceMode( Moonlight::RenderFaceMode::Both ); } },
            { "SetBlendMode", []( StandardMaterial& m ) { m.SetRenderMode( Moonlight::RenderingMode::Transparent ); m.SetBlendMode( Moonlight::BlendMode::Additive ); } },
            { "SetSupportsInstancing", []( StandardMaterial& m ) { m.SetSupportsInstancing( false ); } },
            { "SetOpacity", []( StandardMaterial& m ) { m.SetOpacity( 0.5f ); } },
            { "SetMetallic", []( StandardMaterial& m ) { m.SetMetallic( 1.f ); } },
            { "SetRoughness", []( StandardMaterial& m ) { m.SetRoughness( 0.1f ); } },
            { "SetNormalStrength", []( StandardMaterial& m ) { m.SetNormalStrength( 2.f ); } },
            { "SetOcclusionStrength", []( StandardMaterial& m ) { m.SetOcclusionStrength( 0.25f ); } },
            { "SetEmissiveColor", []( StandardMaterial& m ) { m.SetEmissiveColor( Vector3( 1.f, 0.5f, 0.f ) ); } },
            { "SetEmissiveIntensity", []( StandardMaterial& m ) { m.SetEmissiveIntensity( 4.f ); } },
            { "SetAlphaCutoff", []( StandardMaterial& m ) { m.SetAlphaCutoff( 0.5f ); } },
            { "SetInvertRoughness", []( StandardMaterial& m ) { m.SetInvertRoughness( true ); } },
            { "SetStretch", []( StandardMaterial& m ) { m.SetStretch( 2.f, Vector3( 0.f, 1.f, 0.f ), Vector3( 0.f, 1.f, 50.f ) ); } },
            { "SetTexture", []( StandardMaterial& m ) { m.SetTexture( Moonlight::TextureType::Opacity, MakeShared<Moonlight::Texture>( Path( "" ) ) ); } },
            { "LoadShader", []( StandardMaterial& m ) { m.LoadShader( "" ); } },
        };
    }
}


TEST_CASE( "Material revision: every setter that changes a value bumps it, and the global count" )
{
    for( const MaterialRevisionTest::Edit& edit : MaterialRevisionTest::StandardEdits() )
    {
        CAPTURE( edit.Name );
        StandardMaterial material;
        const uint32_t before = material.GetRevision();
        const uint64_t changes = Moonlight::MaterialRevision::GetChangeCount();
        const uint64_t drawState = material.GetDrawStateHash();
        edit.Apply( material );
        CHECK( material.GetRevision() != before );
        CHECK( Moonlight::MaterialRevision::GetChangeCount() != changes );
        // Each one changes something a mesh command takes from the material (LoadShader("") aside:
        // it only drops the shader, which is not loaded in tests either way).
        if( std::string( edit.Name ) != "LoadShader" )
        {
            CHECK( material.GetDrawStateHash() != drawState );
        }
    }
}


TEST_CASE( "Material revision: setting the value a field already has is not a change" )
{
    for( const MaterialRevisionTest::Edit& edit : MaterialRevisionTest::StandardEdits() )
    {
        const std::string name = edit.Name;
        if( name == "LoadShader" || name == "SetTexture" )
        {
            continue;   // a new shader or texture object each time
        }
        CAPTURE( edit.Name );
        StandardMaterial material;
        edit.Apply( material );
        const uint32_t settled = material.GetRevision();
        edit.Apply( material );
        CHECK( material.GetRevision() == settled );
    }

    StandardMaterial material;
    auto texture = MakeShared<Moonlight::Texture>( Path( "" ) );
    material.SetTexture( Moonlight::TextureType::Diffuse, texture );
    const uint32_t settled = material.GetRevision();
    material.SetTexture( Moonlight::TextureType::Diffuse, texture );
    CHECK( material.GetRevision() == settled );
    material.SetTexture( Moonlight::TextureType::Diffuse, nullptr );
    CHECK( material.GetRevision() != settled );
}


TEST_CASE( "Material revision: bulk writes bump it" )
{
    StandardMaterial source;
    source.SetDiffuseColor( Vector3( 0.1f, 0.2f, 0.3f ) );
    source.SetMetallic( 0.7f );
    json saved;
    source.OnSerialize( saved );

    StandardMaterial loaded;
    uint32_t before = loaded.GetRevision();
    loaded.OnDeserialize( saved );
    CHECK( loaded.GetRevision() != before );
    CHECK( loaded.GetInstanceBatchKey() == source.GetInstanceBatchKey() );

    StandardMaterial copied;
    before = copied.GetRevision();
    copied.CopyValues( &source );
    CHECK( copied.GetRevision() != before );

    before = loaded.GetRevision();
    loaded.ClearTextures();
    CHECK( loaded.GetRevision() != before );

    // A copy is a new material (a new pointer), so it keeps the value; assigning over one changes it.
    StandardMaterial copy( source );
    CHECK( copy.GetRevision() == source.GetRevision() );
    Moonlight::MaterialRevision revision;
    Moonlight::MaterialRevision other;
    other.Bump();
    const uint32_t assignedBefore = revision.Get();
    revision = other;
    CHECK( revision.Get() != assignedBefore );

    before = source.GetRevision();
    source.MarkChanged();
    CHECK( source.GetRevision() != before );
}


TEST_CASE( "Material revision: foliage settings and shader graphs" )
{
    FoliageMaterial foliage;
    uint32_t before = foliage.GetRevision();
    FoliageSettings settings = foliage.Foliage;
    settings.BranchSway = 1.25f;
    foliage.SetFoliage( settings );
    CHECK( foliage.GetRevision() != before );

    json saved;
    foliage.OnSerialize( saved );
    FoliageMaterial loaded;
    before = loaded.GetRevision();
    loaded.OnDeserialize( saved );
    CHECK( loaded.GetRevision() != before );
    CHECK( loaded.GetInstanceBatchKey() == foliage.GetInstanceBatchKey() );

    ShaderGraphMaterial graph;
    before = graph.GetRevision();
    graph.SetGraph( "" );
    CHECK( graph.GetRevision() != before );
}


TEST_CASE( "Material revision: external changes move both counts" )
{
    const uint64_t changes = Moonlight::MaterialRevision::GetChangeCount();
    const uint64_t external = Moonlight::MaterialRevision::GetExternalChangeCount();
    Moonlight::MaterialRevision::MarkExternalChange();
    CHECK( Moonlight::MaterialRevision::GetChangeCount() != changes );
    CHECK( Moonlight::MaterialRevision::GetExternalChangeCount() != external );

    // A material's own change is not an external one.
    StandardMaterial material;
    const uint64_t externalAfter = Moonlight::MaterialRevision::GetExternalChangeCount();
    material.SetRoughness( 0.9f );
    CHECK( Moonlight::MaterialRevision::GetExternalChangeCount() == externalAfter );
}


TEST_CASE( "Standard material stretch: off leaves the surface alone, on draws it out toward the point and thins it" )
{
    StandardMaterial material;
    // Off by default: nothing moves and the bounds stay as they are.
    CHECK_FALSE( material.GetStretch().Active() );
    AABB box( Vector3( -1.f, 0.f, -1.f ), Vector3( 1.f, 2.f, 1.f ) );
    material.ExpandBounds( box );
    CHECK( box.Min.z == doctest::Approx( -1.f ) );
    CHECK( box.Max.z == doctest::Approx( 1.f ) );
    // The other fields don't count while it is off: such materials still batch together.
    const uint64_t key = material.GetInstanceBatchKey();
    material.SetStretchGradient( 0.9f );
    CHECK( material.GetInstanceBatchKey() == key );
    material.SetStretchGradient( 0.35f );

    // About (0, 1, 0), toward +z, five lengths added, evenly.
    material.SetStretchGradient( 0.f );
    material.SetStretch( 5.f, Vector3( 0.f, 1.f, 0.f ), Vector3( 0.f, 1.f, 100.f ) );
    CHECK( material.GetInstanceBatchKey() != key );
    const Moonlight::VertexStretch even = material.GetStretch();
    REQUIRE( even.Active() );
    // The centre stays put; a point ahead goes six times as far; one off the axis comes in.
    CHECK( glm::length( even.Apply( glm::vec3( 0.f, 1.f, 0.f ) ) - glm::vec3( 0.f, 1.f, 0.f ) ) < 1e-5f );
    CHECK( even.Apply( glm::vec3( 0.f, 1.f, 0.5f ) ).z == doctest::Approx( 3.f ) );
    CHECK( even.Apply( glm::vec3( 0.f, 1.f, -0.5f ) ).z == doctest::Approx( -3.f ) );
    const glm::vec3 side = even.Apply( glm::vec3( 0.4f, 1.f, 0.f ) );
    CHECK( side.x == doctest::Approx( 0.4f / std::sqrt( 6.f ) ) );
    CHECK( side.z == doctest::Approx( 0.f ) );
    CHECK( even.ScaleAt( glm::vec3( 0.f, 1.f, 0.f ) ).x == doctest::Approx( 6.f ) );

    // With a gradient the end nearer the point lengthens more than the far end.
    material.SetStretchGradient( 0.5f );
    const Moonlight::VertexStretch tidal = material.GetStretch();
    const float ahead = tidal.Apply( glm::vec3( 0.f, 1.f, 0.9f ) ).z;
    const float behind = -tidal.Apply( glm::vec3( 0.f, 1.f, -0.9f ) ).z;
    CHECK( ahead > behind );
    CHECK( behind > 0.9f );
    CHECK( tidal.ScaleAt( glm::vec3( 0.f, 1.f, 0.9f ) ).x > tidal.ScaleAt( glm::vec3( 0.f, 1.f, -0.9f ) ).x );
    // In order along the way: no point overtakes another.
    float last = -1e9f;
    for( float s = -3.f; s <= 3.f; s += 0.25f )
    {
        const float at = tidal.Apply( glm::vec3( 0.f, 1.f, s ) ).z;
        CHECK( at > last );
        last = at;
    }

    // The bounds reach as far as the stretched corners, and still hold the box as it was.
    material.ExpandBounds( box );
    CHECK( box.Max.z >= tidal.Apply( glm::vec3( 1.f, 2.f, 1.f ) ).z - 1e-4f );
    CHECK( box.Min.z <= tidal.Apply( glm::vec3( 1.f, 2.f, -1.f ) ).z + 1e-4f );
    CHECK( box.Min.x <= -1.f );
    CHECK( box.Max.x >= 1.f );

    // It saves, and loads back the same.
    json saved;
    material.OnSerialize( saved );
    StandardMaterial loaded;
    loaded.OnDeserialize( saved );
    CHECK( loaded.GetInstanceBatchKey() == material.GetInstanceBatchKey() );
    // Nowhere to stretch toward: off.
    loaded.SetStretch( 5.f, Vector3( 1.f, 2.f, 3.f ), Vector3( 1.f, 2.f, 3.f ) );
    CHECK_FALSE( loaded.GetStretch().Active() );
}


TEST_CASE( "Standard material stretch: gathered surfaces meet at the point, split ones draw once for each colour" )
{
    // Two surfaces a metre either side of the line, drawn out the same way, gathered at one point.
    const Vector3 point( 0.f, 1.f, 12.f );
    StandardMaterial left;
    StandardMaterial right;
    for( StandardMaterial* material : { &left, &right } )
    {
        const float x = material == &left ? -1.f : 1.f;
        material->SetStretchGradient( 0.f );
        material->SetStretch( 5.f, Vector3( x, 1.f, 0.f ), Vector3( x, 1.f, 100.f ) );
    }
    const uint64_t apart = left.GetInstanceBatchKey();
    // What is two metres ahead of each centre lands on the point.
    left.SetStretchGather( 1.f, point, 2.f );
    right.SetStretchGather( 1.f, point, 2.f );
    CHECK( left.GetInstanceBatchKey() != apart );
    const Moonlight::VertexStretch a = left.GetStretch();
    const Moonlight::VertexStretch b = right.GetStretch();
    // Their centres stay where they are; the reach is at the point, what was across the axis
    // there still across it and as wide, and past it they go on from the point; half way there a point is three
    // quarters of the way to the line from its centre to the point.
    CHECK( a.Apply( glm::vec3( -1.f, 1.f, 0.f ) ).x == doctest::Approx( -1.f ) );
    CHECK( glm::length( a.Apply( glm::vec3( -1.f, 1.f, 2.f ) ) - glm::vec3( 0.f, 1.f, 12.f ) ) < 1e-4f );
    const float thin = 1.f / std::sqrt( 6.f );
    CHECK( glm::length( a.Apply( glm::vec3( -1.2f, 1.3f, 2.f ) ) - glm::vec3( -0.2f * thin, 1.f + 0.3f * thin, 12.f ) ) < 1e-4f );
    CHECK( glm::length( b.Apply( glm::vec3( 1.f, 1.f, 2.f ) ) - glm::vec3( 0.f, 1.f, 12.f ) ) < 1e-4f );
    CHECK( a.Apply( glm::vec3( -1.f, 1.f, 3.f ) ).x == doctest::Approx( 0.f ) );
    CHECK( a.Apply( glm::vec3( -1.f, 1.f, 1.f ) ).x == doctest::Approx( -0.625f ) );
    // However far the point is: a surface that would not have stretched that far still lands on it.
    left.SetStretchGather( 1.f, Vector3( 3.f, 4.f, 60.f ), 2.f );
    CHECK( glm::length( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, 2.f ) ) - glm::vec3( 3.f, 4.f, 60.f ) ) < 1e-3f );
    left.SetStretchGather( 1.f, point, 2.f );
    // What is behind the centre is left alone.
    CHECK( a.Apply( glm::vec3( -1.f, 1.f, -1.f ) ).x == doctest::Approx( -1.f ) );
    // From a metre behind the centre: what was there stays, and the centre itself is on its
    // way in (a third of the way along, five ninths of the way over).
    left.SetStretchGather( 1.f, point, 2.f, -1.f );
    CHECK( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, -1.f ) ).x == doctest::Approx( -1.f ) );
    CHECK( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, 0.f ) ).x == doctest::Approx( -1.f + 5.f / 9.f / 3.f ) );
    CHECK( glm::length( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, 2.f ) ) - glm::vec3( 0.f, 1.f, 12.f ) ) < 1e-4f );
    // Swirled: the way in winds round the line through the point (here the z axis through
    // x 0, y 1) and still lands on it. Half way along it is three quarters of the way to the
    // straight line in, 0.625 off to -x; half a turn of swirl has turned it a quarter turn about
    // +z by then, to -y.
    left.SetStretchGather( 1.f, point, 2.f, 0.f, 0.5f );
    {
        const Moonlight::VertexStretch swirled = left.GetStretch();
        CHECK( glm::length( swirled.Apply( glm::vec3( -1.f, 1.f, 2.f ) ) - glm::vec3( 0.f, 1.f, 12.f ) ) < 1e-4f );
        const glm::vec3 half = swirled.Apply( glm::vec3( -1.f, 1.f, 1.f ) );
        CHECK( std::fabs( half.x ) < 1e-4f );
        CHECK( half.y == doctest::Approx( 0.375f ) );
        CHECK( half.z == doctest::Approx( 6.f ) );
        float packed[20];
        swirled.Pack( packed );
        CHECK( packed[18] == doctest::Approx( 0.5f ) );
        CHECK( packed[19] == doctest::Approx( 1.f ) );
        // The bounds hold the swing out to the side.
        AABB swung( Vector3( -1.1f, 0.9f, 0.f ), Vector3( -0.9f, 1.1f, 2.f ) );
        swirled.Expand( swung );
        CHECK( swung.Min.y <= 0.375f );
    }
    // What is past the point runs on from it along the axis, three times as far with a run of 3.
    left.SetStretchGather( 1.f, point, 2.f, 0.f, 0.f, 3.f );
    CHECK( glm::length( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, 3.f ) ) - glm::vec3( 0.f, 1.f, 30.f ) ) < 1e-4f );
    left.SetStretchGather( 1.f, point, 2.f );
    // Half gathered: half the way.
    left.SetStretchGather( 0.5f, point, 2.f );
    CHECK( left.GetStretch().Apply( glm::vec3( -1.f, 1.f, 2.f ) ).x == doctest::Approx( -0.5f ) );

    // Split: three draws, the red and blue strands either side of the green, each later draw
    // nearer the eye. Off, transparent or unstretched: one.
    CHECK( left.GetChannelDraws() == 1 );
    const uint64_t whole_key = left.GetInstanceBatchKey();
    const uint32_t revision = left.GetRevision();
    left.SetStretchSplit( 0.05f, 0.25f );
    CHECK( left.GetChannelDraws() == 3 );
    CHECK( left.GetInstanceBatchKey() != whole_key );
    CHECK( left.GetRevision() != revision );
    float red[16];
    float green[16];
    float blue[16];
    float whole[16];
    left.GetStretch().Pack( red, 0 );
    left.GetStretch().Pack( green, 1 );
    left.GetStretch().Pack( blue, 2 );
    left.GetStretch().Pack( whole );
    CHECK( red[9] == doctest::Approx( -0.05f ) );
    CHECK( green[9] == 0.f );
    CHECK( blue[9] == doctest::Approx( 0.05f ) );
    CHECK( whole[9] == 0.f );
    CHECK( red[15] == 0.f );
    CHECK( green[15] > 0.1f );
    CHECK( blue[15] > green[15] );
    CHECK( whole[15] == 0.f );
    CHECK( red[10] == doctest::Approx( 0.25f ) );
    // The bounds hold the strands.
    AABB box( Vector3( -1.5f, 0.5f, -0.5f ), Vector3( -0.5f, 1.5f, 0.5f ) );
    left.ExpandBounds( box );
    CHECK( box.Min.x <= -1.55f + 1e-4f );
    // It saves, and loads back the same.
    json saved;
    left.OnSerialize( saved );
    StandardMaterial loaded;
    loaded.OnDeserialize( saved );
    CHECK( loaded.GetInstanceBatchKey() == left.GetInstanceBatchKey() );
    CHECK( loaded.GetChannelDraws() == 3 );
    left.SetStretch( 0.f, Vector3( -1.f, 1.f, 0.f ), Vector3( -1.f, 1.f, 100.f ) );
    CHECK( left.GetChannelDraws() == 1 );
}
