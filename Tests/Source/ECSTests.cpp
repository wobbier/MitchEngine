#include <doctest/doctest.h>

#include "Engine/World.h"
#include "ECS/Core.h"
#include "Components/Transform.h"
#include "Math/Bounds.h"
#include "World/SceneSerializer.h"
#if USING( ME_SCRIPTING )
#include "Scripting/Bindings/BindingContext.h"
#include "Scripting/Bindings/Components/Transform.bindings.h"
#endif
#include <memory>
#include <string>
#include <vector>

namespace ECSTest
{
    struct LifecycleLog
    {
        std::vector<std::string> Events;
        void Clear() { Events.clear(); }
        bool Has( const std::string& event ) const
        {
            for( const std::string& e : Events )
            {
                if( e == event )
                {
                    return true;
                }
            }
            return false;
        }
    };

    LifecycleLog g_log;

    class Health
        : public Component<Health>
    {
        ME_REFLECTABLE( Health )
    public:
        Health() : Component( "Health" ) {}
        explicit Health( int value ) : Component( "Health" ), Value( value ) {}

        void Init() override { g_log.Events.push_back( "Init" ); }
        void OnEnable() override { g_log.Events.push_back( "Enable" ); }
        void OnDisable() override { g_log.Events.push_back( "Disable" ); }
        void OnDestroy() override { g_log.Events.push_back( "Destroy" ); }

        int Value = 100;
        EntityHandle Target;
    };

    class Frozen
        : public Component<Frozen>
    {
    public:
        Frozen() : Component( "Frozen" ) {}
        void OnSerialize( json& ) override {}
        void OnDeserialize( const json& ) override {}
    };

    class Shield
        : public Component<Shield>
    {
    public:
        Shield() : Component( "Shield" ) {}
        void OnSerialize( json& ) override {}
        void OnDeserialize( const json& ) override {}
    };

    class HealthCore
        : public Core<HealthCore>
    {
    public:
        HealthCore() : Base( ComponentFilter().Requires<Health>().Excludes<Frozen>() ) {}

        void OnEntityAdded( Entity& ) override { ++Added; }
        void OnEntityRemoved( Entity& ) override { ++Removed; }
        void OnEntityDestroyed( Entity& ) override { ++Destroyed; }

        int Added = 0;
        int Removed = 0;
        int Destroyed = 0;
    };

    class ProtectedCore
        : public Core<ProtectedCore>
    {
    public:
        ProtectedCore() : Base( ComponentFilter().RequiresOneOf<Shield>().RequiresOneOf<Frozen>() ) {}
    };

    std::shared_ptr<World> MakeWorld()
    {
        auto world = std::make_shared<World>();
        world->IsLoading = false;
        return world;
    }
}

using namespace ECSTest;

ME_REFLECT_BEGIN( ECSTest::Health )
    ME_FIELD( Value );
    ME_FIELD( Target );
ME_REFLECT_END()


TEST_CASE( "ECS: entities have generational ids and handles go stale" )
{
    auto world = MakeWorld();
    EntityHandle a = world->CreateEntity( "A" );
    REQUIRE( a );
    CHECK( a->GetName() == "A" );
    CHECK( world->GetEntityCount() == 1 );

    const EntityID oldId = a.GetID();
    a->MarkForDelete();
    a->MarkForDelete();   // double delete must be harmless
    CHECK( a );           // deferred until the sync point
    world->Simulate();
    CHECK_FALSE( a );
    CHECK( world->GetEntityCount() == 0 );

    // The slot is reused with a new generation; the old id never resolves to the new entity.
    EntityHandle b = world->CreateEntity( "B" );
    CHECK( b.GetID().Index == oldId.Index );
    CHECK( b.GetID().Generation != oldId.Generation );
    CHECK_FALSE( world->EntityExists( oldId ) );
    CHECK( world->FindEntityByIDValue( b.GetID().Value() ) == b );
}


TEST_CASE( "ECS: components add, get and defer removal" )
{
    auto world = MakeWorld();
    g_log.Clear();
    EntityHandle e = world->CreateEntity();

    Health& health = e->AddComponent<Health>( 42 );
    CHECK( health.Value == 42 );
    CHECK( g_log.Has( "Init" ) );
    CHECK( e->HasComponent<Health>() );
    CHECK( e->TryGetComponent<Health>() == &health );
    CHECK( e->TryGetComponent<Shield>() == nullptr );
    CHECK( &e->AddComponent<Health>() == &health );   // adding twice returns the existing one
    CHECK( health.Parent == e );

    world->Simulate();
    CHECK( g_log.Has( "Enable" ) );

    g_log.Clear();
    e->RemoveComponent<Health>();
    CHECK( e->HasComponent<Health>() );   // still there until the sync point
    world->Simulate();
    CHECK_FALSE( e->HasComponent<Health>() );
    CHECK( g_log.Has( "Disable" ) );
    CHECK( g_log.Has( "Destroy" ) );
}


TEST_CASE( "ECS: component addresses are stable across many additions" )
{
    auto world = MakeWorld();
    EntityHandle first = world->CreateEntity();
    Health* firstHealth = &first->AddComponent<Health>( 1 );
    for( int i = 0; i < 2000; ++i )
    {
        world->CreateEntity()->AddComponent<Health>( i );
    }
    CHECK( first->TryGetComponent<Health>() == firstHealth );
    CHECK( firstHealth->Value == 1 );
}


TEST_CASE( "ECS: core membership follows filters, activation and enabled state" )
{
    HealthCore core;   // declared first: cores must outlive the world that references them
    auto world = MakeWorld();
    world->AddCore( core );

    EntityHandle e = world->CreateEntity();
    e->AddComponent<Health>();
    world->Simulate();
    CHECK( core.GetEntities().size() == 1 );
    CHECK( core.Added == 1 );

    // Excludes<Frozen>
    e->AddComponent<Frozen>();
    world->Simulate();
    CHECK( core.GetEntities().empty() );
    CHECK( core.Removed == 1 );

    e->RemoveComponent<Frozen>();
    world->Simulate();
    CHECK( core.GetEntities().size() == 1 );

    // Disabled components don't count toward filters.
    e->GetComponent<Health>().SetEnabled( false );
    world->Simulate();
    CHECK( core.GetEntities().empty() );
    e->GetComponent<Health>().SetEnabled( true );
    world->Simulate();
    CHECK( core.GetEntities().size() == 1 );

    // Inactive entities leave every core.
    e->SetActive( false );
    world->Simulate();
    CHECK( core.GetEntities().empty() );
    CHECK_FALSE( e->IsActiveInHierarchy() );
    e->SetActive( true );
    world->Simulate();
    CHECK( core.GetEntities().size() == 1 );

    // Destroying removes and notifies.
    e->MarkForDelete();
    world->Simulate();
    CHECK( core.GetEntities().empty() );
    CHECK( core.Destroyed == 1 );
}


TEST_CASE( "ECS: RequiresOneOf rejects entities with none of the components" )
{
    ProtectedCore core;
    auto world = MakeWorld();
    world->AddCore( core );

    EntityHandle plain = world->CreateEntity();
    plain->AddComponent<Health>();
    EntityHandle shielded = world->CreateEntity();
    shielded->AddComponent<Shield>();
    world->Simulate();

    REQUIRE( core.GetEntities().size() == 1 );
    CHECK( core.GetEntities()[0] == *shielded.Get() );
}


TEST_CASE( "ECS: cores see entities that existed before the core was added" )
{
    HealthCore core;
    auto world = MakeWorld();
    EntityHandle e = world->CreateEntity();
    e->AddComponent<Health>();
    world->Simulate();

    world->AddCore( core );
    world->Simulate();
    CHECK( core.GetEntities().size() == 1 );
}


TEST_CASE( "ECS: destroying a parent destroys its children; activity is inherited" )
{
    auto world = MakeWorld();
    EntityHandle parent = world->CreateEntity( "Parent" );
    EntityHandle child = world->CreateEntity( "Child" );
    EntityHandle grandchild = world->CreateEntity( "Grandchild" );
    Transform& parentTransform = parent->AddComponent<Transform>();
    Transform& childTransform = child->AddComponent<Transform>();
    grandchild->AddComponent<Transform>().SetParent( childTransform );
    childTransform.SetParent( parentTransform );
    grandchild->AddComponent<Health>();
    world->Simulate();
    CHECK( grandchild->IsActiveInHierarchy() );

    parent->SetActive( false );
    world->Simulate();
    CHECK_FALSE( child->IsActiveInHierarchy() );
    CHECK_FALSE( grandchild->IsActiveInHierarchy() );
    CHECK( grandchild->IsActiveSelf() );

    parent->SetActive( true );
    world->Simulate();
    CHECK( grandchild->IsActiveInHierarchy() );

    g_log.Clear();
    parent->MarkForDelete();
    world->Simulate();
    CHECK_FALSE( parent );
    CHECK_FALSE( child );
    CHECK_FALSE( grandchild );
    CHECK( g_log.Has( "Destroy" ) );
    CHECK( world->GetEntityCount() == 0 );
}


TEST_CASE( "ECS: GUIDs are unique and resolve entity references" )
{
    auto world = MakeWorld();
    EntityHandle a = world->CreateEntity();
    EntityHandle b = world->CreateEntity();
    CHECK( a->GetGUID() != 0 );
    CHECK( a->GetGUID() != b->GetGUID() );
    CHECK( world->FindEntityByGUID( b->GetGUID() ) == b );

    Health& health = a->AddComponent<Health>();
    health.Target = b;

    json saved;
    a->GetComponent<Health>().Serialize( saved );
    CHECK( SceneSerializer::GUIDFromJson( saved["Target"] ) == b->GetGUID() );

    EntityHandle c = world->CreateEntity();
    Health& loaded = c->AddComponent<Health>();
    {
        SerializationWorldScope scope( world.get() );
        loaded.Deserialize( saved );
    }
    CHECK( loaded.Target == b );
}


TEST_CASE( "ECS: adding a component to an inactive entity leaves it inactive (ME-60)" )
{
    ProtectedCore protectedCore;    // outlives the world
    auto world = MakeWorld();
    world->AddCore( protectedCore );
    EntityHandle entity = world->CreateEntity();
    entity->AddComponent<Health>( 1 );
    entity->SetActive( false );
    world->Simulate();

    entity->AddComponent<Shield>();
    world->Simulate();
    // By name, the way the editor's Add Component does it.
    REQUIRE( entity->AddComponentByName( "Transform" ) != nullptr );
    world->Simulate();
    CHECK_FALSE( entity->IsActiveSelf() );
    CHECK_FALSE( entity->IsActiveInHierarchy() );
    CHECK( protectedCore.GetEntities().empty() );
    int visited = 0;
    world->Each<Health, Shield>( [&]( Entity&, Health&, Shield& ) { ++visited; } );
    CHECK( visited == 0 );

    // Under an inactive parent, too.
    EntityHandle parent = world->CreateEntity();
    parent->AddComponent<Transform>();
    parent->SetActive( false );
    EntityHandle child = world->CreateEntity();
    child->AddComponent<Transform>().SetParent( parent->GetComponent<Transform>() );
    world->Simulate();
    child->AddComponent<Frozen>();
    world->Simulate();
    CHECK( child->IsActiveSelf() );
    CHECK_FALSE( child->IsActiveInHierarchy() );
    CHECK( protectedCore.GetEntities().empty() );

    // Activated, both join the core.
    entity->SetActive( true );
    parent->SetActive( true );
    world->Simulate();
    CHECK( protectedCore.GetEntities().size() == 2 );
}

TEST_CASE( "ECS: World::Each visits matching active entities" )
{
    auto world = MakeWorld();
    for( int i = 0; i < 10; ++i )
    {
        EntityHandle e = world->CreateEntity();
        e->AddComponent<Health>( i );
        if( i % 2 == 0 )
        {
            e->AddComponent<Shield>();
        }
        if( i == 4 )
        {
            e->SetActive( false );
        }
    }
    world->Simulate();

    int visited = 0;
    int sum = 0;
    world->Each<Health, Shield>( [&]( Entity&, Health& health, Shield& ) {
        ++visited;
        sum += health.Value;
    } );
    CHECK( visited == 4 );                  // 0, 2, 6, 8 (4 is inactive)
    CHECK( sum == 0 + 2 + 6 + 8 );

    // Either order of the types visits the same entities (the smaller pool drives the walk).
    int reversed = 0;
    world->Each<Shield, Health>( [&]( Entity&, Shield&, Health& ) { ++reversed; } );
    CHECK( reversed == 4 );

    // Components added during the walk aren't visited, and the walk survives the pool growing.
    int added = 0;
    world->Each<Health>( [&]( Entity& entity, Health& ) {
        ++added;
        EntityHandle extra = world->CreateEntity();
        extra->AddComponent<Health>( 100 );
        CHECK( entity.HasComponent<Health>() );
    } );
    CHECK( added == 9 );                    // the 10 entities minus the inactive one

    // Reading a type nobody has never creates its pool (reads may run on jobs).
    CHECK( world->FindComponentPool<Frozen>() == nullptr );
    world->Each<Health, Frozen>( [&]( Entity&, Health&, Frozen& ) { FAIL( "nothing has Frozen" ); } );
    EntityHandle probe = world->CreateEntity();
    CHECK( probe->TryGetComponent<Frozen>() == nullptr );
    CHECK( world->FindComponentPool<Frozen>() == nullptr );
}


TEST_CASE( "Transform: moving a parent updates cached child matrices" )
{
    auto world = MakeWorld();
    Transform& parent = world->CreateEntity()->AddComponent<Transform>();
    Transform& child = world->CreateEntity()->AddComponent<Transform>();
    child.SetParent( parent );
    child.SetPosition( Vector3( 1.f, 0.f, 0.f ) );

    CHECK( child.GetWorldPosition().x == doctest::Approx( 1.f ) );   // caches the child matrix

    parent.SetPosition( Vector3( 10.f, 0.f, 0.f ) );                 // regression: child used to stay stale
    CHECK( child.GetWorldPosition().x == doctest::Approx( 11.f ) );

    parent.SetPosition( Vector3( 20.f, 0.f, 0.f ) );
    Transform::UpdateAll( *world );
    CHECK_FALSE( child.IsDirty() );
    CHECK( child.GetWorldPosition().x == doctest::Approx( 21.f ) );
}


TEST_CASE( "Transform: UpdateAll resolves what is dirty wherever it sits, and only walks to it" )
{
    auto world = std::make_shared<World>();
    auto make = [&world]( const char* InName, Transform* InParent ) -> Transform& {
        EntityHandle entity = world->CreateEntity( InName );
        Transform& transform = entity->AddComponent<Transform>();
        if( InParent )
        {
            transform.SetParent( *InParent );
        }
        return transform;
    };
    // root -> a -> b -> c, and a wide branch of siblings at rest beside them.
    Transform& root = make( "Root", nullptr );
    Transform& a = make( "A", &root );
    Transform& b = make( "B", &a );
    Transform& c = make( "C", &b );
    Transform& rest = make( "Rest", &root );
    std::vector<Transform*> still;
    for( int i = 0; i < 300; ++i )
    {
        still.push_back( &make( "Still", &rest ) );
        still.back()->SetPosition( Vector3( static_cast<float>( i ), 0.f, 0.f ) );
    }
    world->Simulate();
    Transform::UpdateAll( *world );
    CHECK_FALSE( c.IsDirty() );
    CHECK_FALSE( still.back()->IsDirty() );

    // A leaf deep in one branch: resolved, and the branch at rest stays as it was.
    c.SetPosition( Vector3( 0.f, 2.f, 0.f ) );
    CHECK( c.IsDirty() );
    Transform::UpdateAll( *world );
    CHECK_FALSE( c.IsDirty() );
    CHECK( c.GetWorldPosition().y == doctest::Approx( 2.f ) );
    CHECK( still[10]->GetWorldPosition().x == doctest::Approx( 10.f ) );

    // A parent moved, then one transform under it read on its own (which resolves that one and its
    // ancestors, and leaves its children dirty): UpdateAll still reaches the children.
    a.SetPosition( Vector3( 5.f, 0.f, 0.f ) );
    CHECK( b.GetWorldPosition().x == doctest::Approx( 5.f ) );
    CHECK_FALSE( a.IsDirty() );
    CHECK_FALSE( b.IsDirty() );
    CHECK( c.IsDirty() );
    Transform::UpdateAll( *world );
    CHECK_FALSE( c.IsDirty() );
    CHECK( c.GetWorldPosition().x == doctest::Approx( 5.f ) );
    CHECK( c.GetWorldPosition().y == doctest::Approx( 2.f ) );

    // A whole branch moved at its top.
    rest.SetPosition( Vector3( 0.f, 0.f, 7.f ) );
    Transform::UpdateAll( *world );
    for( Transform* transform : still )
    {
        REQUIRE_FALSE( transform->IsDirty() );
    }
    CHECK( still[42]->GetWorldPosition().x == doctest::Approx( 42.f ) );
    CHECK( still[42]->GetWorldPosition().z == doctest::Approx( 7.f ) );

    // A dirty subtree moved under a branch at rest, and a transform made after the last update.
    c.SetPosition( Vector3( 0.f, 3.f, 0.f ) );
    c.SetParent( *still[0] );
    Transform& late = make( "Late", still[1] );
    late.SetPosition( Vector3( 0.f, 1.f, 0.f ) );
    Transform::UpdateAll( *world );
    CHECK_FALSE( c.IsDirty() );
    CHECK_FALSE( late.IsDirty() );
    CHECK( c.GetWorldPosition().y == doctest::Approx( 3.f ) );
    CHECK( c.GetWorldPosition().z == doctest::Approx( 7.f ) );
    CHECK( late.GetWorldPosition().x == doctest::Approx( 1.f ) );
    CHECK( late.GetWorldPosition().y == doctest::Approx( 1.f ) );

    // A subtree detached (it becomes a root) and moved.
    b.DetachFromParent();
    b.SetPosition( Vector3( -4.f, 0.f, 0.f ) );
    Transform::UpdateAll( *world );
    CHECK_FALSE( b.IsDirty() );
    CHECK( b.GetWorldPosition().x == doctest::Approx( -4.f ) );
}


TEST_CASE( "Transform: world space setters, rotation and reparenting" )
{
    auto world = MakeWorld();
    Transform& parent = world->CreateEntity()->AddComponent<Transform>();
    Transform& child = world->CreateEntity()->AddComponent<Transform>();
    parent.SetPosition( Vector3( 0.f, 5.f, 0.f ) );
    parent.SetRotation( Vector3( 0.f, 90.f, 0.f ) );
    parent.SetScale( 2.f );
    child.SetParent( parent );

    child.SetWorldPosition( Vector3( 3.f, 5.f, 4.f ) );
    const Vector3 world0 = child.GetWorldPosition();
    CHECK( world0.x == doctest::Approx( 3.f ).epsilon( 0.001 ) );
    CHECK( world0.z == doctest::Approx( 4.f ).epsilon( 0.001 ) );

    // Reparenting with keepWorldTransform preserves the world pose.
    Transform& other = world->CreateEntity()->AddComponent<Transform>();
    other.SetPosition( Vector3( -7.f, 1.f, 2.f ) );
    child.SetParent( other, true );
    const Vector3 world1 = child.GetWorldPosition();
    CHECK( world1.x == doctest::Approx( 3.f ).epsilon( 0.001 ) );
    CHECK( world1.y == doctest::Approx( 5.f ).epsilon( 0.001 ) );
    CHECK( world1.z == doctest::Approx( 4.f ).epsilon( 0.001 ) );

    // Cycles are refused.
    other.SetParent( child );
    CHECK( other.GetParentTransform() == nullptr );

    // LookAt points Front() at the target.
    Transform& looker = world->CreateEntity()->AddComponent<Transform>();
    looker.LookAt( Vector3( 10.f, 0.f, 0.f ) );
    const Vector3 front = looker.Front();
    CHECK( front.x == doctest::Approx( 1.f ).epsilon( 0.001 ) );
    CHECK( std::abs( front.z ) < 0.001f );

    // Translate in local space follows the rotation.
    looker.Translate( Vector3( 0.f, 0.f, 2.f ), TransformSpace::Self );
    CHECK( looker.GetWorldPosition().x == doctest::Approx( 2.f ).epsilon( 0.001 ) );
}


#if USING( ME_SCRIPTING )
TEST_CASE( "Transform: script rotation stays continuous through full turns on every local axis" )
{
    auto world = MakeWorld();
    const WeakPtr<World> previousWorld = ScriptBindings::GetWorld();
    ScriptBindings::SetWorld( world );
    ScriptEngineAPI api{};
    Register_TransformBindings( api );

    Transform& parent = world->CreateEntity()->AddComponent<Transform>();
    parent.SetRotation( Vector3( -20.f, 35.f, 10.f ) );
    EntityHandle entity = world->CreateEntity();
    Transform& transform = entity->AddComponent<Transform>();
    transform.SetParent( parent );
    const Quaternion initial = Quaternion::FromEulerDegrees( Vector3( 15.f, 100.f, -25.f ) );

    for( int axis = 0; axis < 3; ++axis )
    {
        for( float direction : { -1.f, 1.f } )
        {
            transform.SetRotation( initial );
            Vector3 delta;
            delta[axis] = direction;
            for( int step = 1; step <= 720; ++step )
            {
                api.Transform_Rotate( entity.GetID(), &delta );
                Vector3 total;
                total[axis] = direction * static_cast<float>( step );
                const Quaternion expected = parent.GetRotation() * initial * Quaternion::FromEulerDegrees( total );
                // Check the rendered orientation, not its non-unique Euler representation.
                CHECK( ( transform.Front() - expected * Vector3::Front ).Length() < 0.001f );
                CHECK( ( transform.Up() - expected * Vector3::Up ).Length() < 0.001f );
            }

            const Quaternion beforePause = transform.GetRotation();
            const Vector3 zero;
            api.Transform_Rotate( entity.GetID(), &zero );
            CHECK( transform.GetRotation().Dot( beforePause ) == doctest::Approx( beforePause.Dot( beforePause ) ) );
        }
    }
    ScriptBindings::SetWorld( previousWorld );
}
#endif


TEST_CASE( "Transform: serializes rotation as a quaternion and reads legacy Euler" )
{
    auto world = MakeWorld();
    Transform& transform = world->CreateEntity()->AddComponent<Transform>();
    transform.Deserialize( json{ { "Position", { 1.f, 2.f, 3.f } }, { "Rotation", { 0.f, 90.f, 0.f } }, { "Scale", { 1.f, 1.f, 1.f } } } );
    CHECK( transform.GetRotationEuler().y == doctest::Approx( 90.f ).epsilon( 0.01 ) );

    json saved;
    transform.Serialize( saved );
    CHECK( saved["Rotation"].size() == 4 );

    Transform& copy = world->CreateEntity()->AddComponent<Transform>();
    copy.Deserialize( saved );
    CHECK( copy.GetRotation().y == doctest::Approx( transform.GetRotation().y ) );
    CHECK( copy.GetPosition().z == doctest::Approx( 3.f ) );
}


TEST_CASE( "Bounds: AABB, sphere and ray tests" )
{
    AABB box( Vector3( -1.f ), Vector3( 1.f ) );
    CHECK( box.Contains( Vector3( 0.5f ) ) );
    CHECK_FALSE( box.Contains( Vector3( 2.f ) ) );

    Ray ray( Vector3( -5.f, 0.f, 0.f ), Vector3( 1.f, 0.f, 0.f ) );
    CHECK( ray.Intersect( box ) == doctest::Approx( 4.f ) );
    Ray miss( Vector3( -5.f, 3.f, 0.f ), Vector3( 1.f, 0.f, 0.f ) );
    CHECK( miss.Intersect( box ) < 0.f );

    Sphere sphere( Vector3( 0.f, 0.f, 10.f ), 2.f );
    Ray forward( Vector3( 0.f ), Vector3( 0.f, 0.f, 1.f ) );
    CHECK( forward.Intersect( sphere ) == doctest::Approx( 8.f ) );

    Matrix4 translate( glm::translate( glm::mat4( 1.f ), glm::vec3( 10.f, 0.f, 0.f ) ) );
    AABB moved = box.Transformed( translate );
    CHECK( moved.Min.x == doctest::Approx( 9.f ) );
    CHECK( moved.Max.x == doctest::Approx( 11.f ) );
}


namespace CoreOrderTest
{
    // Priorities would run them Zeta(-5), Alpha(0), Beta(0), Gamma(10); the constraints say
    // Gamma before Alpha, and Zeta after Beta.
    class OrderAlphaCore : public Core<OrderAlphaCore>
    {
    public:
        OrderAlphaCore() : Base( ComponentFilter() ) { RunsAfter( "OrderGammaCore" ); }
    };

    class OrderBetaCore : public Core<OrderBetaCore>
    {
    public:
        OrderBetaCore() : Base( ComponentFilter() ) {}
    };

    class OrderGammaCore : public Core<OrderGammaCore>
    {
    public:
        OrderGammaCore() : Base( ComponentFilter() ) { Priority = 10; }
    };

    class OrderZetaCore : public Core<OrderZetaCore>
    {
    public:
        OrderZetaCore() : Base( ComponentFilter() ) { Priority = -5; RunsAfter<OrderBetaCore>(); RunsBefore( "NotInThisWorld" ); }
    };

    // A cycle: each waits for the other.
    class CycleOneCore : public Core<CycleOneCore>
    {
    public:
        CycleOneCore() : Base( ComponentFilter() ) { RunsAfter( "CycleTwoCore" ); }
    };

    class CycleTwoCore : public Core<CycleTwoCore>
    {
    public:
        CycleTwoCore() : Base( ComponentFilter() ) { RunsAfter( "CycleOneCore" ); }
    };

    std::vector<std::string> LoadedOrder( const World& InWorld )
    {
        std::vector<std::string> names;
        for( const BaseCore* core : InWorld.GetLoadedCores() )
        {
            names.push_back( core->GetName() );
        }
        return names;
    }
}

ME_REGISTER_CORE( CoreOrderTest::OrderAlphaCore )
ME_REGISTER_CORE( CoreOrderTest::OrderBetaCore )
ME_REGISTER_CORE( CoreOrderTest::OrderGammaCore )
ME_REGISTER_CORE( CoreOrderTest::OrderZetaCore )
ME_REGISTER_CORE( CoreOrderTest::CycleOneCore )
ME_REGISTER_CORE( CoreOrderTest::CycleTwoCore )

TEST_CASE( "ECS: cores run in priority order unless RunsAfter / RunsBefore say otherwise" )
{
    using namespace CoreOrderTest;
    auto world = MakeWorld();
    for( const char* name : { "OrderAlphaCore", "OrderBetaCore", "OrderGammaCore", "OrderZetaCore" } )
    {
        REQUIRE( world->AddCoreByName( name ) );
    }
    // Beta is first free by priority, then Zeta (waiting on Beta, priority -5) and Gamma (10)
    // before the Alpha waiting on it.
    CHECK( LoadedOrder( *world ) == std::vector<std::string>{ "OrderBetaCore", "OrderZetaCore", "OrderGammaCore", "OrderAlphaCore" } );

    // A cycle still orders every core (by priority, then name).
    auto cyclic = MakeWorld();
    REQUIRE( cyclic->AddCoreByName( "CycleTwoCore" ) );
    REQUIRE( cyclic->AddCoreByName( "CycleOneCore" ) );
    CHECK( LoadedOrder( *cyclic ) == std::vector<std::string>{ "CycleOneCore", "CycleTwoCore" } );
}


namespace
{
    class SingletonClock
        : public Component<SingletonClock>
    {
    public:
        SingletonClock() : Component( "SingletonClock" ) {}
        void OnSerialize( json& ) override {}
        void OnDeserialize( const json& ) override {}
        int Ticks = 0;
    };
}

TEST_CASE( "ECS: World singletons are per world, made on first use, never saved with the scene, and outlive scene loads (NET-16)" )
{
    std::shared_ptr<World> a = std::make_shared<World>();
    std::shared_ptr<World> b = std::make_shared<World>();
    a->IsLoading = false;
    b->IsLoading = false;
    CHECK( a->FindSingleton<SingletonClock>() == nullptr );
    a->Singleton<SingletonClock>().Ticks = 5;
    b->Singleton<SingletonClock>().Ticks = 9;
    a->Singleton<SingletonClock>().Ticks += 1;
    REQUIRE( a->FindSingleton<SingletonClock>() != nullptr );
    CHECK( a->FindSingleton<SingletonClock>()->Ticks == 6 );
    CHECK( b->FindSingleton<SingletonClock>()->Ticks == 9 );
    CHECK( &a->Singleton<SingletonClock>() == a->FindSingleton<SingletonClock>() );

    // On a hidden entity of its own scene: a saved scene doesn't carry it, ForEachEntity doesn't
    // visit it and GetEntityCount doesn't count it.
    const EntityID holder = a->FindSingleton<SingletonClock>()->Parent.GetID();
    CHECK( a->IsSingletonEntity( holder ) );
    CHECK( a->GetEntityScene( holder ) == World::kSingletonScene );
    CHECK( a->GetEntityCount() == 0 );
    a->CreateEntity( "Visible" );
    a->Simulate();
    CHECK( a->GetEntityCount() == 1 );
    int holders = 0;
    int visited = 0;
    a->ForEachEntity( [&]( Entity& InEntity ) {
        ++visited;
        holders += a->IsSingletonEntity( InEntity.GetId() ) ? 1 : 0;
    } );
    CHECK( holders == 0 );
    CHECK( visited == 1 );
    const json saved = SceneSerializer::SerializeWorld( *a, nullptr );
    const std::string text = saved.dump();
    CHECK( text.find( "Visible" ) != std::string::npos );
    CHECK( text.find( "World Singletons" ) == std::string::npos );

    // A scene load (Unload) clears the scene's entities, not the world's singletons (ME-297).
    a->Unload();
    REQUIRE( a->FindSingleton<SingletonClock>() != nullptr );
    CHECK( a->FindSingleton<SingletonClock>()->Ticks == 6 );
    CHECK( a->GetEntityCount() == 0 );
    CHECK( a->IsSingletonEntity( holder ) );

    // Nor does the editor's Stop (Destroy: every entity and core), which keeps using the world:
    // the holder goes only with the World, so a later first Singleton<T>() still only adds a
    // component (ME-297).
    SingletonClock* clock = a->FindSingleton<SingletonClock>();
    a->CreateEntity( "Play-mode" );
    a->Simulate();
    a->Destroy();
    CHECK( a->GetEntityCount() == 0 );
    CHECK( a->IsSingletonEntity( holder ) );
    REQUIRE( a->FindSingleton<SingletonClock>() == clock );
    CHECK( clock->Ticks == 6 );
}
