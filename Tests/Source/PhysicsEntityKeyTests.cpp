#include <doctest/doctest.h>
#include "Components/Physics/Colliders.h"
#include "Components/Physics/Rigidbody.h"
#include "Components/Transform.h"
#include "Core/UpdateContext.h"
#include "Cores/PhysicsCore.h"
#include "Engine/World.h"
#include "Physics/PhysicsEntityKeys.h"
#include "Physics/RaycastHit.h"
#include <cstdint>
#include <memory>

// WEB-17: the physics cores keep 32-bit keys in Box2D / Box3D user data, so an entity id survives a
// 32-bit pointer (wasm32) with its generation (the high 32 bits of EntityID::Value) intact.

TEST_CASE( "Physics entity keys: an id with non-zero high bits comes back through a 32-bit key" )
{
    PhysicsEntityKeys keys;
    const EntityID id( 7, 0x80000003u );
    REQUIRE( ( id.Value() >> 32 ) != 0 );

    const uint32_t key = keys.Register( id );
    CHECK( key != PhysicsEntityKeys::kNone );

    // What a 32-bit pointer would keep of the user data: the low 32 bits of its integer value.
    void* userData = PhysicsEntityKeys::ToUserData( key );
    const uint32_t truncated = static_cast<uint32_t>( reinterpret_cast<uintptr_t>( userData ) );
    CHECK( truncated == key );
    CHECK( PhysicsEntityKeys::FromUserData( userData ) == key );

    const EntityID back = keys.Resolve( truncated );
    CHECK( back == id );
    CHECK( back.Value() == id.Value() );
}


TEST_CASE( "Physics entity keys: null, unknown and re-registered slots" )
{
    PhysicsEntityKeys keys;
    CHECK( keys.Register( EntityID() ) == PhysicsEntityKeys::kNone );
    CHECK( keys.Resolve( PhysicsEntityKeys::kNone ).IsNull() );
    CHECK( keys.Resolve( 12345 ).IsNull() );

    // Slot 0 is a real slot: its key is not the null key.
    const uint32_t first = keys.Register( EntityID( 0, 1 ) );
    CHECK( first != PhysicsEntityKeys::kNone );
    CHECK( keys.Resolve( first ) == EntityID( 0, 1 ) );

    // A slot handed to a newer entity: the older entity's key no longer resolves (to anything).
    const uint32_t older = keys.Register( EntityID( 4, 2 ) );
    CHECK( keys.Resolve( older ) == EntityID( 4, 2 ) );
    const uint32_t newer = keys.Register( EntityID( 4, 3 ) );
    CHECK( older != newer );
    CHECK( keys.Resolve( newer ) == EntityID( 4, 3 ) );
    CHECK( keys.Resolve( older ).IsNull() );

    // Slots past the key's index range get no key rather than a wrong one.
    CHECK( keys.Register( EntityID( PhysicsEntityKeys::kIndexMask, 1 ) ) == PhysicsEntityKeys::kNone );
    CHECK( keys.Register( EntityID( PhysicsEntityKeys::kIndexMask - 1, 1 ) ) != PhysicsEntityKeys::kNone );

    keys.Clear();
    CHECK( keys.Resolve( newer ).IsNull() );
}


TEST_CASE( "Physics entity keys: a destroyed entity's key never names the entity reusing its slot" )
{
    std::shared_ptr<World> world = std::make_shared<World>();
    world->IsLoading = false;
    PhysicsEntityKeys keys;

    // The old entity's body was keyed, then the entity was destroyed while its body lingered
    // (an orphaned character capsule is removed only at the next step).
    EntityHandle old = world->CreateEntity( "Old" );
    const EntityID oldId = old->GetId();
    const uint32_t oldKey = keys.Register( oldId );
    world->DestroyEntity( old );
    world->Simulate();
    CHECK( !world->GetEntity( keys.Resolve( oldKey ) ) );

    // A new entity reuses the slot and gets its own body.
    EntityHandle fresh = world->CreateEntity( "Fresh" );
    REQUIRE( fresh->GetId().Index == oldId.Index );
    const uint32_t freshKey = keys.Register( fresh->GetId() );

    CHECK( keys.Resolve( oldKey ) != fresh->GetId() );
    CHECK( keys.Resolve( oldKey ).IsNull() );
    CHECK( !world->GetEntity( keys.Resolve( oldKey ) ) );
    CHECK( world->GetEntity( keys.Resolve( freshKey ) ) == fresh );
}


namespace PhysicsEntityKeyTest
{
    struct TestContext
        : public UpdateContext
    {
        using UpdateContext::FixedDeltaTime;
    };
}


TEST_CASE( "Physics entity keys: queries find an entity in a reused slot, never the stale id" )
{
    PhysicsCore physics;
    std::shared_ptr<World> world = std::make_shared<World>();
    world->IsLoading = false;
    world->AddCore( physics );

    // Destroy an entity so the next one reuses its slot with a newer generation.
    EntityHandle first = world->CreateEntity( "First" );
    const EntityID stale = first->GetId();
    world->DestroyEntity( first );
    world->Simulate();

    EntityHandle box = world->CreateEntity( "Box" );
    box->AddComponent<Transform>().SetPosition( Vector3( 0.f, 0.f, 0.f ) );
    box->AddComponent<BoxCollider>().Size = Vector3( 1.f, 1.f, 1.f );
    world->Simulate();
    REQUIRE( box->GetId().Index == stale.Index );
    REQUIRE( box->GetId().Generation != stale.Generation );
    REQUIRE( ( box->GetId().Value() >> 32 ) != 0 );

    PhysicsEntityKeyTest::TestContext context;
    context.FixedDeltaTime = 1.f / 60.f;
    physics.FixedUpdate( context );
    physics.Update( context );

    RaycastHit hit;
    REQUIRE( physics.Raycast( Vector3( 0.f, 10.f, 0.f ), Vector3( 0.f, -1.f, 0.f ), 20.f, hit ) );
    CHECK( hit.Entity == box );
    CHECK( hit.Entity->GetId() == box->GetId() );
    CHECK( !world->GetEntity( stale ) );

    const std::vector<EntityHandle> overlaps = physics.OverlapSphere( Vector3( 0.f, 0.f, 0.f ), 2.f );
    REQUIRE( overlaps.size() == 1 );
    CHECK( overlaps.front() == box );
}
