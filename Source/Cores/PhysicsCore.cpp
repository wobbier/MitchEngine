#include "PCH.h"
#include <optional>
#include <Profiling/FrameStats.h>
#include <Jobs/BackgroundLane.h>
#include "PhysicsCore.h"
#include "Components/Graphics/Mesh.h"
#include "Components/Graphics/Terrain.h"
#include "Cores/TerrainCore.h"
#include "Components/Physics/CharacterController.h"
#include "Components/Physics/Colliders.h"
#include "Components/Physics/PhysicsJoint.h"
#include "Components/Physics/Rigidbody.h"
#include "Components/Transform.h"
#include "ECS/ComponentFilter.h"
#include "Engine/ProjectSettings.h"
#include "Engine/World.h"
#include "Graphics/MeshData.h"
#include "Physics/Box3DUtils.h"
#include "Physics/PhysicsDebugDraw.h"
#include "Physics/PhysicsEntityKeys.h"
#include "Physics/PhysicsHash.h"
#include "Physics/TerrainCollisionCook.h"
#include "Core/CommandLine.h"
#include "optick.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>
#include <unordered_set>

#if USING( ME_EDITOR )
#include <imgui.h>
#endif

using namespace Box3DUtils;
using namespace PhysicsHash;

namespace
{
    constexpr int kSubSteps = 4;
    constexpr float kPi = 3.14159265358979f;

    b3WorldId WorldId( uint64_t InValue )
    {
        b3WorldId id;
        std::memcpy( &id, &InValue, sizeof( id ) );
        return id;
    }

    uint64_t PackWorld( b3WorldId InId )
    {
        uint64_t value = 0;
        std::memcpy( &value, &InId, sizeof( InId ) );
        return value;
    }

    bool SamePose( const Vector3& InPositionA, const Quaternion& InRotationA, const Vector3& InPositionB, const Quaternion& InRotationB )
    {
        constexpr float kEpsilon = 1e-5f;
        return std::abs( InPositionA.x - InPositionB.x ) < kEpsilon && std::abs( InPositionA.y - InPositionB.y ) < kEpsilon && std::abs( InPositionA.z - InPositionB.z ) < kEpsilon
            && std::abs( InRotationA.x - InRotationB.x ) < kEpsilon && std::abs( InRotationA.y - InRotationB.y ) < kEpsilon && std::abs( InRotationA.z - InRotationB.z ) < kEpsilon
            && std::abs( InRotationA.w - InRotationB.w ) < kEpsilon;
    }

    Vector3 AbsVector( const Vector3& v )
    {
        return Vector3( std::abs( v.x ), std::abs( v.y ), std::abs( v.z ) );
    }

    Vector3 Scale( const Vector3& a, const Vector3& b )
    {
        return Vector3( a.x * b.x, a.y * b.y, a.z * b.z );
    }

    Quaternion Nlerp( const Quaternion& a, const Quaternion& b, float t )
    {
        const float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        const float sign = dot < 0.f ? -1.f : 1.f;
        Quaternion q( a.x + ( b.x * sign - a.x ) * t, a.y + ( b.y * sign - a.y ) * t, a.z + ( b.z * sign - a.z ) * t, a.w + ( b.w * sign - a.w ) * t );
        const float length = std::sqrt( q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w );
        return length > 0.f ? Quaternion( q.x / length, q.y / length, q.z / length, q.w / length ) : b;
    }

    // Shortest rotation taking +InFrom (unit) to InTo (unit).
    b3Quat RotationBetween( b3Vec3 InFrom, b3Vec3 InTo )
    {
        const float d = b3Dot( InFrom, InTo );
        if( d < -0.9999f )
        {
            b3Vec3 axis = std::abs( InFrom.x ) < 0.9f ? b3Cross( InFrom, b3Vec3{ 1.f, 0.f, 0.f } ) : b3Cross( InFrom, b3Vec3{ 0.f, 1.f, 0.f } );
            axis = b3Normalize( axis );
            return b3Quat{ axis, 0.f };
        }
        const b3Vec3 c = b3Cross( InFrom, InTo );
        b3Quat q{ c, 1.f + d };
        const float length = std::sqrt( q.v.x * q.v.x + q.v.y * q.v.y + q.v.z * q.v.z + q.s * q.s );
        return b3Quat{ b3Vec3{ q.v.x / length, q.v.y / length, q.v.z / length }, q.s / length };
    }

    // Copies what we set on a joint definition, keeping the defaults' validation cookie and thresholds.
    void ApplyJointBase( b3JointDef& InOut, const b3JointDef& InBase )
    {
        InOut.bodyIdA = InBase.bodyIdA;
        InOut.bodyIdB = InBase.bodyIdB;
        InOut.localFrameA = InBase.localFrameA;
        InOut.localFrameB = InBase.localFrameB;
        InOut.collideConnected = InBase.collideConnected;
        InOut.userData = InBase.userData;
    }


    // User data holds a 32-bit key, not the 64-bit id (Physics/PhysicsEntityKeys.h).
    EntityHandle EntityFromUserData( World& InWorld, const PhysicsEntityKeys& InKeys, void* InUserData )
    {
        return InWorld.GetEntity( InKeys.Resolve( PhysicsEntityKeys::FromUserData( InUserData ) ) );
    }

    uint64_t IdValueOf( const PhysicsEntityKeys& InKeys, void* InUserData )
    {
        return InKeys.Resolve( PhysicsEntityKeys::FromUserData( InUserData ) ).Value();
    }

    void* UserDataFor( PhysicsEntityKeys& InKeys, Entity& InEntity )
    {
        return PhysicsEntityKeys::ToUserData( InKeys.Register( InEntity.GetId() ) );
    }

    b3Filter FilterFor( Entity& InEntity )
    {
        b3Filter filter = b3DefaultFilter();
        filter.categoryBits = PhysicsLayers::Bit( InEntity.GetLayer() );
        filter.maskBits = ProjectSettings::Get().GetCollisionMask( InEntity.GetLayer() );
        return filter;
    }

    b3QueryFilter QueryFilterFor( uint32_t InLayerMask )
    {
        b3QueryFilter filter = b3DefaultQueryFilter();
        filter.categoryBits = ~0ull;
        filter.maskBits = InLayerMask;
        return filter;
    }

    template<typename T>
    T* Enabled( Entity& InEntity )
    {
        T* component = InEntity.TryGetComponent<T>();
        return component && component->IsEnabled() ? component : nullptr;
    }

    bool HasAnyCollider( Entity& InEntity )
    {
        Terrain* terrain = Enabled<Terrain>( InEntity );
        return Enabled<BoxCollider>( InEntity ) || Enabled<SphereCollider>( InEntity ) || Enabled<CapsuleCollider>( InEntity ) || Enabled<MeshCollider>( InEntity )
            || ( terrain && terrain->Collision && terrain->GetData() );
    }

    bool HasTriangleMesh( Entity& InEntity )
    {
        MeshCollider* collider = Enabled<MeshCollider>( InEntity );
        Terrain* terrain = Enabled<Terrain>( InEntity );
        return ( collider && !collider->Convex ) || ( terrain && terrain->Collision && terrain->GetData() );
    }
}


PhysicsCore::PhysicsCore()
    : Base( ComponentFilter().Requires<Transform>().RequiresOneOf<Rigidbody>().RequiresOneOf<BoxCollider>().RequiresOneOf<SphereCollider>()
        .RequiresOneOf<CapsuleCollider>().RequiresOneOf<MeshCollider>().RequiresOneOf<CharacterController>().RequiresOneOf<PhysicsJoint>().RequiresOneOf<Terrain>() )
{
    SetIsSerializable( false );
}


PhysicsCore::~PhysicsCore()
{
    DestroyWorld();
}


void PhysicsCore::Init()
{
    // A new World (scene load): start from a fresh simulation.
    DestroyWorld();
    CreateWorld();
}


void PhysicsCore::OnRemovedFromWorld()
{
    DestroyWorld();
}


void PhysicsCore::OnStart()
{
    m_simulating = true;
    m_simTick = 0;
    SetGravity( ProjectSettings::Get().Gravity );
    // Bodies exist from the first frame of play (queries in OnStart work).
    SyncBodies();
    SyncJoints();
    // Interpolation starts from where everything is now.
    for( auto& [id, record] : m_bodies )
    {
        record.PreviousPosition = record.CurrentPosition = record.AppliedPosition;
        record.PreviousRotation = record.CurrentRotation = record.AppliedRotation;
    }
}


void PhysicsCore::OnStop()
{
    m_simulating = false;
}


void PhysicsCore::CreateWorld()
{
    b3WorldDef def = b3DefaultWorldDef();
    def.gravity = ToB3( ProjectSettings::Get().Gravity );
    def.workerCount = std::max<uint32_t>( 1, Jobs::JobSystem::Get().GetThreadCount() );
    def.enqueueTask = reinterpret_cast<b3EnqueueTaskCallback*>( &PhysicsCore::EnqueueTask );
    def.finishTask = &PhysicsCore::FinishTask;
    def.userTaskContext = this;
    def.createDebugShape = &PhysicsDebugDraw::CreateDebugShape;
    def.destroyDebugShape = &PhysicsDebugDraw::DestroyDebugShape;
    m_world = PackWorld( b3CreateWorld( &def ) );
    b3World_SetPreSolveCallback( WorldId( m_world ), []( b3ShapeId shapeA, b3ShapeId shapeB, b3Pos, b3Vec3, void* ctx ) -> bool {
        const PhysicsCore* self = static_cast<const PhysicsCore*>( ctx );
        // The shape user data is the collider entity, including children of compound bodies.
        auto passes = [self]( b3ShapeId host, b3ShapeId traveller ) {
            const uint64_t id = IdValueOf( self->m_entityKeys, b3Shape_GetUserData( host ) );
            if( !self->HasPortalHost( id ) ) return false;
            const b3AABB bounds = b3Shape_GetAABB( traveller );
            const Vector3 center = FromB3( b3MulSV( 0.5f, b3Add( bounds.lowerBound, bounds.upperBound ) ) );
            const Vector3 extents = FromB3( b3MulSV( 0.5f, b3Sub( bounds.upperBound, bounds.lowerBound ) ) );
            return self->FitsPortalPassage( id, center, extents );
        };
        return !passes( shapeA, shapeB ) && !passes( shapeB, shapeA );
    }, this );
}


void PhysicsCore::DestroyWorld()
{
    if( m_world != 0 && b3World_IsValid( WorldId( m_world ) ) )
    {
        b3DestroyWorld( WorldId( m_world ) );
    }
    m_world = 0;
    m_groundBody = 0;
    m_entityKeys.Clear();
    // Bodies died with the world. Components keep their stale ids, which Box3D rejects (the world
    // generation is part of every id); entities aren't touched since their World may be gone.
    m_bodies.clear();
    m_characterBodies.clear();
    m_portalPassages.clear();
    for( auto& [mesh, hull] : m_hulls )
    {
        b3DestroyHull( static_cast<b3HullData*>( hull ) );
    }
    m_hulls.clear();
    for( auto& [mesh, data] : m_meshes )
    {
        b3DestroyMesh( static_cast<b3MeshData*>( data ) );
    }
    m_meshes.clear();
    m_terrainMeshes.clear();
    if( m_terrainCook.valid() ) { m_terrainCook.wait(); try { m_terrainCook.get(); } catch( ... ) {} }
    m_terrainCookSource.reset();
    m_terrainCollisionMeshes.clear();
}


void* PhysicsCore::EnqueueTask( void* InTask, void* InTaskContext, void* InUserContext, const char* )
{
    PhysicsCore* self = static_cast<PhysicsCore*>( InUserContext );
    b3TaskCallback* task = reinterpret_cast<b3TaskCallback*>( InTask );
    if( self->m_taskCount >= static_cast<int>( self->m_tasks.size() ) )
    {
        task( InTaskContext );   // out of slots: run inline
        return nullptr;
    }
    PhysicsTask& slot = self->m_tasks[self->m_taskCount++];
    slot.Task = InTask;
    slot.Context = InTaskContext;
    Jobs::JobSystem::Get().Submit( slot.Counter, []( void* context, uint32_t, uint32_t ) {
        PhysicsTask* job = static_cast<PhysicsTask*>( context );
        reinterpret_cast<b3TaskCallback*>( job->Task )( job->Context );
    }, &slot, 0, 1, "Physics Task" );
    return &slot;
}


void PhysicsCore::FinishTask( void* InUserTask, void* )
{
    if( InUserTask )
    {
        Jobs::JobSystem::Get().Wait( static_cast<PhysicsTask*>( InUserTask )->Counter );
    }
}


void PhysicsCore::RelativePose( Transform& InCollider, Transform& InOwner, Vector3& OutPosition, Quaternion& OutRotation ) const
{
    // Walk up the local transforms (exact and stable, unlike differencing world matrices).
    Vector3 position;
    Quaternion rotation;
    Transform* node = &InCollider;
    while( node && node != &InOwner )
    {
        position = node->GetPosition() + node->GetRotation() * Scale( node->GetScale(), position );
        rotation = node->GetRotation() * rotation;
        node = node->GetParentTransform();
    }
    // The body frame is unscaled: apply the owner's scale to the offset.
    OutPosition = Scale( InOwner.GetWorldScale(), position );
    OutRotation = rotation;
}


uint64_t PhysicsCore::ComputeShapeSignature( Entity& InOwner, const std::vector<ColliderEntry>& InColliders ) const
{
    uint64_t h = 0x5ba9e5ULL;
    Transform& owner = InOwner.GetComponent<Transform>();
    h = MixVector( h, owner.GetWorldScale(), true );
    for( const ColliderEntry& entry : InColliders )
    {
        Entity& entity = *entry.Entity.Get();
        Transform& transform = entity.GetComponent<Transform>();
        h = Mix( h, entity.GetId().Value() );
        h = Mix( Mix( h, entity.GetLayer() ), ProjectSettings::Get().GetCollisionMask( entity.GetLayer() ) );
        h = MixVector( h, transform.GetWorldScale(), true );
        if( &transform != &owner )
        {
            Vector3 position;
            Quaternion rotation;
            RelativePose( transform, owner, position, rotation );
            h = MixVector( h, position, true );
            h = Mix( Mix( Mix( Mix( h, Quantized( rotation.x ) ), Quantized( rotation.y ) ), Quantized( rotation.z ) ), Quantized( rotation.w ) );
        }
        if( BoxCollider* box = Enabled<BoxCollider>( entity ) )
        {
            h = MixVector( Mix( Mix( h, 1 ), box->SettingsHash() ), box->Size );
        }
        if( SphereCollider* sphere = Enabled<SphereCollider>( entity ) )
        {
            h = Mix( Mix( Mix( h, 2 ), sphere->SettingsHash() ), Bits( sphere->Radius ) );
        }
        if( CapsuleCollider* capsule = Enabled<CapsuleCollider>( entity ) )
        {
            h = Mix( Mix( Mix( Mix( Mix( h, 3 ), capsule->SettingsHash() ), Bits( capsule->Radius ) ), Bits( capsule->Height ) ), static_cast<uint64_t>( capsule->Direction ) );
        }
        if( MeshCollider* meshCollider = Enabled<MeshCollider>( entity ) )
        {
            Mesh* mesh = entity.TryGetComponent<Mesh>();
            h = Mix( Mix( Mix( Mix( h, 4 ), meshCollider->SettingsHash() ), meshCollider->Convex ? 1 : 0 ), reinterpret_cast<uintptr_t>( mesh ? mesh->MeshReferece : nullptr ) );
        }
        if( Terrain* terrain = Enabled<Terrain>( entity ); terrain && terrain->Collision )
        {
            h = Mix( h, 5 );
            if( auto data = terrain->GetData() )
            {
                h = Mix( h, data->AssetGUID );
                for( const auto& tile : data->CollisionTiles ) h = Mix( h, reinterpret_cast<uintptr_t>( tile.get() ) );
            }
            h = Mix( Mix( h, Bits( terrain->Friction ) ), Bits( terrain->Restitution ) );
        }
    }
    return h;
}


const void* PhysicsCore::GetHull( Moonlight::MeshData* InMesh )
{
    if( !InMesh || InMesh->CollisionPositions.size() < 4 )
    {
        return nullptr;
    }
    auto found = m_hulls.find( InMesh );
    if( found != m_hulls.end() )
    {
        return found->second;
    }
    std::vector<b3Vec3> points;
    points.reserve( InMesh->CollisionPositions.size() );
    for( const Vector3& position : InMesh->CollisionPositions )
    {
        points.push_back( ToB3( position ) );
    }
    // Box3D caps the hull's half-edges; simplify until it fits (smooth meshes like cylinders need it).
    b3HullData* hull = nullptr;
    for( int maxVertices : { 40, 28, 16, 8 } )
    {
        hull = b3CreateHull( points.data(), static_cast<int>( points.size() ), std::min( maxVertices, static_cast<int>( B3_MAX_HULL_VERTICES ) ) );
        if( hull )
        {
            break;
        }
    }
    if( !hull )
    {
        BRUH( "Physics: couldn't build a convex hull for a mesh collider (degenerate mesh?)" );
        return nullptr;
    }
    m_hulls[InMesh] = hull;
    return hull;
}


const void* PhysicsCore::GetTriangleMesh( Moonlight::MeshData* InMesh )
{
    if( !InMesh || InMesh->CollisionIndices.size() < 3 )
    {
        return nullptr;
    }
    auto found = m_meshes.find( InMesh );
    if( found != m_meshes.end() )
    {
        return found->second;
    }
    std::vector<b3Vec3> vertices;
    vertices.reserve( InMesh->CollisionPositions.size() );
    for( const Vector3& position : InMesh->CollisionPositions )
    {
        vertices.push_back( ToB3( position ) );
    }
    std::vector<int32_t> indices( InMesh->CollisionIndices.begin(), InMesh->CollisionIndices.end() );
    b3MeshDef def = {};
    def.vertices = vertices.data();
    def.stride = sizeof( b3Vec3 );
    def.indices = indices.data();
    def.vertexCount = static_cast<int>( vertices.size() );
    def.triangleCount = static_cast<int>( indices.size() / 3 );
    def.weldVertices = true;
    def.weldTolerance = 0.0001f;
    def.identifyEdges = true;
    b3MeshData* data = b3CreateMesh( &def, nullptr, 0 );
    if( !data )
    {
        BRUH( "Physics: couldn't build a triangle mesh collider" );
        return nullptr;
    }
    m_meshes[InMesh] = data;
    return data;
}


uint64_t PhysicsCore::EnsureGroundBody()
{
    if( !IsBody( m_groundBody ) )
    {
        b3BodyDef def = b3DefaultBodyDef();
        def.type = b3_staticBody;
        m_groundBody = Pack( b3CreateBody( WorldId( m_world ), &def ) );
    }
    return m_groundBody;
}


const std::vector<void*>* PhysicsCore::GetTerrainMeshes( std::shared_ptr<const TerrainData::ResidentTerrain> InData )
{
    if( auto found = m_terrainMeshes.find( InData.get() ); found != m_terrainMeshes.end() ) return &found->second.Meshes;
    TerrainMeshCache cache;
    cache.Source = InData;
    for( const auto& tile : InData->CollisionTiles )
    {
        if( auto found = m_terrainCollisionMeshes.find( tile.get() ); found != m_terrainCollisionMeshes.end() )
        {
            if( !found->second.Mesh ) return nullptr; // Failed cooks retry only after a source reload.
            cache.Meshes.push_back( found->second.Mesh ); continue;
        }
        OPTICK_EVENT( "PhysicsCore::CookTerrainTile" );
        std::shared_ptr<void> ownership;
        if( InData->Streamed )
        {
            if( !m_terrainCook.valid() )
            {
                m_terrainCookSource = tile;
                try
                {
                    m_terrainCook = Jobs::BackgroundLane::Get().Submit( "Terrain Cook", [tile]() {
                        OPTICK_EVENT( "TerrainPhysics::Cook" );
                        return TerrainPhysics::Cook( *tile );
                    } );
                    if( CommandLine::GetFloat( "--frame-time", 0 ) > 0 ) m_terrainCook.wait();
                }
                catch( const std::exception& e )
                {
                    BRUH( std::string( "Could not schedule terrain collision: " ) + e.what() );
                    m_terrainCollisionMeshes.emplace( tile.get(), TerrainCollisionCache{ tile, nullptr, {} } ); m_terrainCookSource.reset();
                }
            }
            return nullptr;
        }
        ownership = TerrainPhysics::Cook( *tile );
        if( !ownership ) { BRUH( "Physics: couldn't build terrain collision; keeping the previous shapes" ); return nullptr; }
        void* mesh = ownership.get();
        m_terrainCollisionMeshes.emplace( tile.get(), TerrainCollisionCache{ tile, mesh, std::move( ownership ) } );
        ++m_terrainCollisionBuilds;
        cache.Meshes.push_back( mesh );
    }
    auto [entry, inserted] = m_terrainMeshes.emplace( InData.get(), std::move( cache ) );
    return &entry->second.Meshes;
}

bool PhysicsCore::BuildShapes( BodyRecord& InRecord, const std::vector<ColliderEntry>& InColliders )
{
    // Prepare a replacement before removing live ground. Cache data is independent of render meshes.
    for( const auto& entry : InColliders )
        if( Terrain* terrain = Enabled<Terrain>( *entry.Entity.Get() ); terrain && terrain->Collision )
            if( auto data = terrain->GetData(); data && !GetTerrainMeshes( data ) ) return false;
    const b3BodyId body = Body( InRecord.Body );
    for( uint64_t shape : InRecord.Shapes )
    {
        const b3ShapeId id = Unpack<b3ShapeId>( shape );
        if( b3Shape_IsValid( id ) )
        {
            b3DestroyShape( id, false );
        }
    }
    InRecord.Shapes.clear();
    InRecord.Meshes.clear();
    InRecord.TerrainSource.reset();

    Transform& owner = InRecord.Owner->GetComponent<Transform>();
    const bool dynamic = b3Body_GetType( body ) == b3_dynamicBody;
    for( const ColliderEntry& entry : InColliders )
    {
        Entity& entity = *entry.Entity.Get();
        Transform& transform = entity.GetComponent<Transform>();
        Vector3 offset;
        Quaternion rotation;
        if( &transform != &owner )
        {
            RelativePose( transform, owner, offset, rotation );
        }
        const b3Transform frame{ ToB3( offset ), ToB3( rotation ) };
        const Vector3 scale = transform.GetWorldScale();
        const Vector3 absScale = AbsVector( scale );

        auto makeDef = [this, &entity]( const ColliderSettings& InSettings ) {
            b3ShapeDef def = b3DefaultShapeDef();
            def.userData = UserDataFor( m_entityKeys, entity );
            def.density = InSettings.Density;
            def.baseMaterial.friction = InSettings.Friction;
            def.baseMaterial.restitution = InSettings.Restitution;
            def.filter = FilterFor( entity );
            def.isSensor = InSettings.IsTrigger;
            def.enableSensorEvents = true;
            def.enableContactEvents = true;
            def.enablePreSolveEvents = HasPortalHost( entity.GetId().Value() );
            def.updateBodyMass = false;
            return def;
        };
        auto centerIn = [&]( const Vector3& InCenter ) { return b3TransformPoint( frame, ToB3( Scale( InCenter, scale ) ) ); };

        if( BoxCollider* box = Enabled<BoxCollider>( entity ) )
        {
            const b3ShapeDef def = makeDef( *box );
            const Vector3 half = Scale( AbsVector( box->Size ), absScale ) * 0.5f;
            const b3BoxHull hull = b3MakeBoxHull( std::max( half.x, 0.001f ), std::max( half.y, 0.001f ), std::max( half.z, 0.001f ) );
            const b3Transform local{ centerIn( box->Center ), frame.q };
            InRecord.Shapes.push_back( Pack( b3CreateTransformedHullShape( body, &def, &hull.base, local, b3Vec3{ 1.f, 1.f, 1.f } ) ) );
        }
        if( SphereCollider* sphere = Enabled<SphereCollider>( entity ) )
        {
            const b3ShapeDef def = makeDef( *sphere );
            const b3Sphere shape{ centerIn( sphere->Center ), std::max( sphere->Radius * std::max( { absScale.x, absScale.y, absScale.z } ), 0.001f ) };
            InRecord.Shapes.push_back( Pack( b3CreateSphereShape( body, &def, &shape ) ) );
        }
        if( CapsuleCollider* capsule = Enabled<CapsuleCollider>( entity ) )
        {
            const b3ShapeDef def = makeDef( *capsule );
            const int axis = static_cast<int>( capsule->Direction );
            const float axisScale = axis == 0 ? absScale.x : ( axis == 1 ? absScale.y : absScale.z );
            const float radialScale = axis == 0 ? std::max( absScale.y, absScale.z ) : ( axis == 1 ? std::max( absScale.x, absScale.z ) : std::max( absScale.x, absScale.y ) );
            const float radius = std::max( capsule->Radius * radialScale, 0.001f );
            const float half = std::max( capsule->Height * axisScale * 0.5f - radius, 0.f );
            b3Vec3 direction = b3Vec3{ axis == 0 ? 1.f : 0.f, axis == 1 ? 1.f : 0.f, axis == 2 ? 1.f : 0.f };
            direction = b3RotateVector( frame.q, direction );
            const b3Vec3 center = centerIn( capsule->Center );
            const b3Capsule shape{ b3MulAdd( center, -half, direction ), b3MulAdd( center, half, direction ), radius };
            InRecord.Shapes.push_back( Pack( b3CreateCapsuleShape( body, &def, &shape ) ) );
        }
        if( MeshCollider* meshCollider = Enabled<MeshCollider>( entity ) )
        {
            Mesh* mesh = entity.TryGetComponent<Mesh>();
            Moonlight::MeshData* data = mesh ? mesh->MeshReferece : nullptr;
            const b3ShapeDef def = makeDef( *meshCollider );
            if( meshCollider->Convex || dynamic )
            {
                if( const b3HullData* hull = static_cast<const b3HullData*>( GetHull( data ) ) )
                {
                    InRecord.Meshes.push_back( data );
                    const b3Transform local{ centerIn( meshCollider->Center ), frame.q };
                    InRecord.Shapes.push_back( Pack( b3CreateTransformedHullShape( body, &def, hull, local, ToB3( scale ) ) ) );
                }
            }
            else if( const b3MeshData* triangles = static_cast<const b3MeshData*>( GetTriangleMesh( data ) ) )
            {
                InRecord.Meshes.push_back( data );
                // Triangle meshes own their body, so they sit at the body origin.
                InRecord.Shapes.push_back( Pack( b3CreateMeshShape( body, &def, triangles, ToB3( scale ) ) ) );
            }
        }
        if( Terrain* terrain = Enabled<Terrain>( entity ); terrain && terrain->Collision )
            if( auto data = terrain->GetData() )
            {
                InRecord.TerrainSource = data;
                b3ShapeDef def = b3DefaultShapeDef();
                def.userData = UserDataFor( m_entityKeys, entity ); def.filter = FilterFor( entity );
                def.baseMaterial.friction = std::clamp( terrain->Friction, 0.f, 2.f );
                def.baseMaterial.restitution = std::clamp( terrain->Restitution, 0.f, 1.f );
                def.enableContactEvents = true; def.enablePreSolveEvents = HasPortalHost( entity.GetId().Value() ); def.updateBodyMass = false;
                for( void* mesh : *GetTerrainMeshes( data ) )
                    InRecord.Shapes.push_back( Pack( b3CreateMeshShape( body, &def, static_cast<b3MeshData*>( mesh ), b3Vec3{ 1.f, 1.f, 1.f } ) ) );
            }
    }

    // Shapes defer their mass update (updateBodyMass = false), which leaves the body flagged until mass
    // is applied. Box3D asserts on any flagged body that reaches the solver, kinematic ones included,
    // and the pass also computes the extents it uses for continuous collision and sleeping.
    // ApplyBodySettings overrides this for dynamic bodies with an explicit Rigidbody mass.
    b3Body_ApplyMassFromShapes( body );
    return true;
}


void PhysicsCore::ApplyBodySettings( BodyRecord& InRecord, Rigidbody* InRigidbody )
{
    const b3BodyId body = Body( InRecord.Body );
    if( !InRigidbody )
    {
        b3Body_SetType( body, b3_staticBody );
        return;
    }
    const b3BodyType type = InRigidbody->Type == BodyType::Static ? b3_staticBody : ( InRigidbody->Type == BodyType::Kinematic ? b3_kinematicBody : b3_dynamicBody );
    if( b3Body_GetType( body ) != type )
    {
        b3Body_SetType( body, type );
    }
    b3Body_SetLinearDamping( body, InRigidbody->LinearDamping );
    b3Body_SetAngularDamping( body, InRigidbody->AngularDamping );
    b3Body_SetGravityScale( body, InRigidbody->GravityScale );
    b3Body_SetBullet( body, InRigidbody->ContinuousCollision );
    b3Body_EnableSleep( body, InRigidbody->CanSleep );
    b3MotionLocks locks = {};
    locks.linearX = InRigidbody->LockPositionX;
    locks.linearY = InRigidbody->LockPositionY;
    locks.linearZ = InRigidbody->LockPositionZ;
    locks.angularX = InRigidbody->LockRotationX;
    locks.angularY = InRigidbody->LockRotationY;
    locks.angularZ = InRigidbody->LockRotationZ;
    b3Body_SetMotionLocks( body, locks );

    if( type == b3_dynamicBody )
    {
        b3Body_ApplyMassFromShapes( body );
        b3MassData mass = b3Body_GetMassData( body );
        if( InRigidbody->Mass > 0.f )
        {
            if( mass.mass > 0.f )
            {
                // Keep the shapes' mass distribution, scaled to the requested mass.
                const float factor = InRigidbody->Mass / mass.mass;
                mass.inertia.cx = b3MulSV( factor, mass.inertia.cx );
                mass.inertia.cy = b3MulSV( factor, mass.inertia.cy );
                mass.inertia.cz = b3MulSV( factor, mass.inertia.cz );
            }
            else
            {
                const float inertia = 0.4f * InRigidbody->Mass * 0.25f;
                mass.inertia = b3Matrix3{ { inertia, 0.f, 0.f }, { 0.f, inertia, 0.f }, { 0.f, 0.f, inertia } };
            }
            mass.mass = InRigidbody->Mass;
            b3Body_SetMassData( body, mass );
        }
    }
}


void PhysicsCore::DestroyRecord( BodyRecord& InRecord )
{
    if( IsBody( InRecord.Body ) )
    {
        b3DestroyBody( Body( InRecord.Body ) );
    }
    if( InRecord.Owner )
    {
        if( Rigidbody* rigidbody = InRecord.Owner->TryGetComponent<Rigidbody>() )
        {
            rigidbody->m_body = 0;
        }
    }
    InRecord.Body = 0;
    InRecord.Shapes.clear();
    InRecord.Meshes.clear();
    InRecord.TerrainSource.reset();
}


void PhysicsCore::CollectMeshCache()
{
    if( m_hulls.empty() && m_meshes.empty() && m_terrainMeshes.empty() && m_terrainCollisionMeshes.empty() )
    {
        return;
    }
    std::unordered_map<Moonlight::MeshData*, bool> used;
    for( const auto& [id, record] : m_bodies )
    {
        for( Moonlight::MeshData* mesh : record.Meshes )
        {
            used[mesh] = true;
        }
    }
    for( auto it = m_hulls.begin(); it != m_hulls.end(); )
    {
        if( used.count( it->first ) == 0 )
        {
            b3DestroyHull( static_cast<b3HullData*>( it->second ) );
            it = m_hulls.erase( it );
        }
        else
        {
            ++it;
        }
    }
    // Triangle data is referenced by its shapes, which are gone by now for unused entries.
    for( auto it = m_meshes.begin(); it != m_meshes.end(); )
    {
        if( used.count( it->first ) == 0 )
        {
            b3DestroyMesh( static_cast<b3MeshData*>( it->second ) );
            it = m_meshes.erase( it );
        }
        else
        {
            ++it;
        }
    }
    std::set<const TerrainData::ResidentTerrain*> terrainSources;
    for( const auto& [id, record] : m_bodies ) if( record.TerrainSource ) terrainSources.insert( record.TerrainSource.get() );
    for( auto it = m_terrainMeshes.begin(); it != m_terrainMeshes.end(); )
    {
        if( terrainSources.contains( it->first ) ) { ++it; continue; }
        it = m_terrainMeshes.erase( it );
    }
    std::set<const TerrainData::CollisionTile*> tiles;
    // New required tiles may be cooked before a whole shape replacement is ready. Keep these
    // warm results, while old body snapshots still pin the shapes currently in the world.
    for( Entity& entity : GetEntities() ) if( entity.IsActiveInHierarchy() )
        if( auto* terrain = Enabled<Terrain>( entity ); terrain && terrain->Collision )
            if( auto data = terrain->GetData() ) for( const auto& tile : data->CollisionTiles ) tiles.insert( tile.get() );
    for( const auto& [id, body] : m_bodies ) if( body.TerrainSource )
        for( const auto& tile : body.TerrainSource->CollisionTiles ) tiles.insert( tile.get() );
    for( const auto& [source, cache] : m_terrainMeshes )
        for( const auto& tile : cache.Source->CollisionTiles ) tiles.insert( tile.get() );
    for( auto it = m_terrainCollisionMeshes.begin(); it != m_terrainCollisionMeshes.end(); )
    {
        if( tiles.contains( it->first ) ) { ++it; continue; }
        it = m_terrainCollisionMeshes.erase( it );
    }
}


void PhysicsCore::SyncNow()
{
    SyncBodies();
}


void PhysicsCore::SyncBodies( float InPhysicsStepSeconds )
{
    OPTICK_EVENT( "PhysicsCore::SyncBodies" );
    if( m_world == 0 )
    {
        return;
    }

    if( auto* terrain = GetWorld().GetCore<TerrainCore>() ) terrain->SyncNow( m_simulating, InPhysicsStepSeconds );
    m_terrainShapesReady = true;
    if( m_terrainCook.valid() && m_terrainCook.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready )
    {
        std::shared_ptr<void> mesh;
        try { mesh = m_terrainCook.get(); } catch( const std::exception& e ) { BRUH( std::string( "Terrain collision cook failed: " ) + e.what() ); }
        m_terrainCollisionMeshes.emplace( m_terrainCookSource.get(), TerrainCollisionCache{ m_terrainCookSource, mesh.get(), mesh } );
        if( mesh ) ++m_terrainCollisionBuilds;
        else BRUH( "Terrain collision cook failed; physics waits until the terrain source is reloaded" );
        m_terrainCookSource.reset();
    }

    // Resolve which body every collider belongs to.
    std::unordered_map<uint64_t, std::vector<ColliderEntry>> collidersByOwner;
    std::unordered_map<uint64_t, EntityHandle> owners;
    for( Entity& entity : GetEntities() )
    {
        if( !entity.IsActiveInHierarchy() || Enabled<CharacterController>( entity ) )
        {
            continue;
        }
        const bool hasRigidbody = Enabled<Rigidbody>( entity ) != nullptr;
        const bool hasCollider = HasAnyCollider( entity );
        if( hasRigidbody )
        {
            owners[entity.GetId().Value()] = entity.GetHandle();
        }
        if( !hasCollider )
        {
            continue;
        }
        Entity* owner = &entity;
        if( !hasRigidbody && !HasTriangleMesh( entity ) )
        {
            // Nearest ancestor with a Rigidbody, else this entity (static).
            for( Transform* parent = entity.GetComponent<Transform>().GetParentTransform(); parent; parent = parent->GetParentTransform() )
            {
                if( parent->Parent && parent->Parent->IsActiveInHierarchy() && Enabled<Rigidbody>( *parent->Parent.Get() ) )
                {
                    owner = parent->Parent.Get();
                    break;
                }
            }
        }
        const uint64_t ownerId = owner->GetId().Value();
        owners[ownerId] = owner->GetHandle();
        collidersByOwner[ownerId].push_back( { entity.GetHandle(), HasTriangleMesh( entity ) } );
    }

    for( auto& [id, record] : m_bodies )
    {
        record.Seen = false;
    }

    const b3WorldId world = WorldId( m_world );
    bool rebuilt = false;
    for( auto& [ownerId, handle] : owners )
    {
        Entity& owner = *handle.Get();
        Transform& transform = owner.GetComponent<Transform>();
        Rigidbody* rigidbody = Enabled<Rigidbody>( owner );
        std::vector<ColliderEntry>& colliders = collidersByOwner[ownerId];
        std::sort( colliders.begin(), colliders.end(), []( const ColliderEntry& a, const ColliderEntry& b ) { return a.Entity->GetId().Value() < b.Entity->GetId().Value(); } );

        BodyRecord& record = m_bodies[ownerId];
        record.Seen = true;
        record.Owner = handle;
        record.HasRigidbody = rigidbody != nullptr;

        const Vector3 position = transform.GetWorldPosition();
        const Quaternion rotation = transform.GetWorldRotation();
        if( !IsBody( record.Body ) )
        {
            b3BodyDef def = b3DefaultBodyDef();
            def.type = b3_staticBody;
            def.position = ToB3( position );
            def.rotation = ToB3( rotation );
            def.userData = UserDataFor( m_entityKeys, owner );
            record.Body = Pack( b3CreateBody( world, &def ) );
            record.BodySignature = 0;
            record.ShapeSignature = 0;
            record.AppliedPosition = record.PreviousPosition = record.CurrentPosition = position;
            record.AppliedRotation = record.PreviousRotation = record.CurrentRotation = rotation;
        }
        if( rigidbody )
        {
            rigidbody->m_body = record.Body;
        }

        const uint64_t shapeSignature = ComputeShapeSignature( owner, colliders );
        uint64_t bodySignature = 0xb0d1ULL;
        if( rigidbody )
        {
            bodySignature = Mix( bodySignature, static_cast<uint64_t>( rigidbody->Type ) );
            for( float value : { rigidbody->Mass, rigidbody->LinearDamping, rigidbody->AngularDamping, rigidbody->GravityScale } )
            {
                bodySignature = Mix( bodySignature, Bits( value ) );
            }
            const bool flags[] = { rigidbody->ContinuousCollision, rigidbody->CanSleep, rigidbody->LockPositionX, rigidbody->LockPositionY, rigidbody->LockPositionZ, rigidbody->LockRotationX, rigidbody->LockRotationY, rigidbody->LockRotationZ };
            for( bool flag : flags )
            {
                bodySignature = Mix( bodySignature, flag ? 1 : 0 );
            }
        }
        const bool shapesChanged = shapeSignature != record.ShapeSignature;
        if( shapesChanged )
        {
            rebuilt = true;
            if( !BuildShapes( record, colliders ) ) { m_terrainShapesReady = false; continue; }
            record.ShapeSignature = shapeSignature;
        }
        if( !shapesChanged )
            for( const auto& entry : colliders ) if( auto* terrain = Enabled<Terrain>( *entry.Entity.Get() ); terrain && terrain->Collision )
            {
                auto source = terrain->GetData();
                // Query/render-only snapshot changes still retire cache ownership, even when
                // the canonical collider list and its shape signature are unchanged.
                if( record.TerrainSource != source ) rebuilt = true;
                record.TerrainSource = std::move( source );
            }
        if( shapesChanged || bodySignature != record.BodySignature )
        {
            ApplyBodySettings( record, rigidbody );
            record.BodySignature = bodySignature;
        }
        if( rigidbody && rigidbody->m_hasPendingVelocity )
        {
            rigidbody->m_hasPendingVelocity = false;
            b3Body_SetLinearVelocity( Body( record.Body ), ToB3( rigidbody->m_pendingVelocity ) );
        }
    }

    // Bodies whose owner is gone, inactive or has nothing left to simulate.
    for( auto it = m_bodies.begin(); it != m_bodies.end(); )
    {
        if( !it->second.Seen || !it->second.Owner )
        {
            DestroyRecord( it->second );
            it = m_bodies.erase( it );
            rebuilt = true;
        }
        else
        {
            ++it;
        }
    }
    if( rebuilt )
    {
        CollectMeshCache();
    }
}


void PhysicsCore::SyncJoints()
{
    OPTICK_EVENT( "PhysicsCore::SyncJoints" );
    const b3WorldId world = WorldId( m_world );
    for( Entity& entity : GetEntities() )
    {
        PhysicsJoint* joint = entity.TryGetComponent<PhysicsJoint>();
        if( !joint )
        {
            continue;
        }
        const bool wanted = joint->IsEnabled() && entity.IsActiveInHierarchy() && !joint->m_broken;
        auto ownRecord = m_bodies.find( entity.GetId().Value() );
        uint64_t bodyA = ( wanted && ownRecord != m_bodies.end() ) ? ownRecord->second.Body : 0;
        uint64_t bodyB = 0;
        if( joint->ConnectedBody )
        {
            auto other = m_bodies.find( joint->ConnectedBody->GetId().Value() );
            bodyB = other != m_bodies.end() ? other->second.Body : 0;
        }
        else if( bodyA != 0 )
        {
            bodyB = EnsureGroundBody();
        }

        uint64_t signature = Mix( Mix( 0x101ULL, bodyA ), bodyB );
        signature = Mix( Mix( signature, static_cast<uint64_t>( joint->Type ) ), joint->CollideConnected ? 1 : 0 );
        signature = MixVector( MixVector( MixVector( signature, joint->Anchor ), joint->Axis ), joint->ConnectedAnchor );
        for( float value : { joint->LowerLimit, joint->UpperLimit, joint->MotorSpeed, joint->MaxMotorForce, joint->SpringFrequency, joint->SpringDamping, joint->Distance, joint->BreakForce } )
        {
            signature = Mix( signature, Bits( value ) );
        }
        signature = Mix( Mix( Mix( signature, joint->UseLimits ? 1 : 0 ), joint->UseMotor ? 1 : 0 ), joint->UseSpring ? 1 : 0 );

        const b3JointId existing = Unpack<b3JointId>( joint->m_joint );
        const bool valid = joint->m_joint != 0 && b3Joint_IsValid( existing );
        if( valid && signature == joint->m_signature )
        {
            continue;
        }
        if( valid )
        {
            b3DestroyJoint( existing, true );
        }
        joint->m_joint = 0;
        joint->m_signature = signature;
        if( !wanted || !IsBody( bodyA ) || !IsBody( bodyB ) || bodyA == bodyB )
        {
            continue;
        }

        // Joint frame at the anchor, its axis taken from this entity's rotation.
        Transform& transform = entity.GetComponent<Transform>();
        const b3Vec3 anchor = ToB3( transform.GetLocalToWorldMatrix().TransformPoint( joint->Anchor ) );
        Vector3 axis = transform.GetWorldRotation() * joint->Axis;
        axis = axis.LengthSquared() > 1e-8f ? axis.Normalized() : Vector3( 0.f, 1.f, 0.f );
        // Revolute joints turn about the frame's z axis, prismatic joints slide along its x axis.
        const b3Vec3 frameAxis = joint->Type == JointType::Slider ? b3Vec3{ 1.f, 0.f, 0.f } : b3Vec3{ 0.f, 0.f, 1.f };
        const b3Quat frameRotation = RotationBetween( frameAxis, ToB3( axis ) );
        // Box3D measures body B relative to body A: A is the connected body (or the ground), B this
        // entity, so positive motor speeds / translations / limits are about this entity's motion.
        const b3WorldTransform poseA = b3Body_GetTransform( Body( bodyB ) );
        const b3WorldTransform poseB = b3Body_GetTransform( Body( bodyA ) );

        b3JointDef base = {};
        base.bodyIdA = Body( bodyB );
        base.bodyIdB = Body( bodyA );
        base.localFrameA = b3Transform{ b3InvRotateVector( poseA.q, b3Sub( anchor, poseA.p ) ), b3InvMulQuat( poseA.q, frameRotation ) };
        base.localFrameB = b3Transform{ b3InvRotateVector( poseB.q, b3Sub( anchor, poseB.p ) ), b3InvMulQuat( poseB.q, frameRotation ) };
        base.collideConnected = joint->CollideConnected;
        base.userData = UserDataFor( m_entityKeys, entity );

        const float toRadians = kPi / 180.f;
        b3JointId created = b3_nullJointId;
        switch( joint->Type )
        {
        case JointType::Fixed:
        {
            b3WeldJointDef def = b3DefaultWeldJointDef();
            ApplyJointBase( def.base, base );
            created = b3CreateWeldJoint( world, &def );
            break;
        }
        case JointType::Hinge:
        {
            b3RevoluteJointDef def = b3DefaultRevoluteJointDef();
            ApplyJointBase( def.base, base );
            def.enableLimit = joint->UseLimits;
            def.lowerAngle = joint->LowerLimit * toRadians;
            def.upperAngle = joint->UpperLimit * toRadians;
            def.enableMotor = joint->UseMotor;
            def.motorSpeed = joint->MotorSpeed * toRadians;
            def.maxMotorTorque = joint->MaxMotorForce;
            def.enableSpring = joint->UseSpring;
            def.hertz = joint->SpringFrequency;
            def.dampingRatio = joint->SpringDamping;
            created = b3CreateRevoluteJoint( world, &def );
            break;
        }
        case JointType::BallSocket:
        {
            b3SphericalJointDef def = b3DefaultSphericalJointDef();
            ApplyJointBase( def.base, base );
            def.enableConeLimit = joint->UseLimits;
            def.coneAngle = std::max( std::abs( joint->UpperLimit ), 1.f ) * toRadians;
            def.enableSpring = joint->UseSpring;
            def.hertz = joint->SpringFrequency;
            def.dampingRatio = joint->SpringDamping;
            created = b3CreateSphericalJoint( world, &def );
            break;
        }
        case JointType::Slider:
        {
            b3PrismaticJointDef def = b3DefaultPrismaticJointDef();
            ApplyJointBase( def.base, base );
            def.enableLimit = joint->UseLimits;
            def.lowerTranslation = joint->LowerLimit;
            def.upperTranslation = joint->UpperLimit;
            def.enableMotor = joint->UseMotor;
            def.motorSpeed = joint->MotorSpeed;
            def.maxMotorForce = joint->MaxMotorForce;
            def.enableSpring = joint->UseSpring;
            def.hertz = joint->SpringFrequency;
            def.dampingRatio = joint->SpringDamping;
            created = b3CreatePrismaticJoint( world, &def );
            break;
        }
        case JointType::Distance:
        {
            b3DistanceJointDef def = b3DefaultDistanceJointDef();
            ApplyJointBase( def.base, base );
            // The other end: ConnectedAnchor on the connected body, or a world point (the ground body
            // sits at the origin).
            def.base.localFrameA = b3Transform{ ToB3( joint->ConnectedAnchor ), b3Quat_identity };
            const b3Vec3 otherEnd = b3Add( poseA.p, b3RotateVector( poseA.q, ToB3( joint->ConnectedAnchor ) ) );
            const float current = b3Length( b3Sub( anchor, otherEnd ) );
            def.length = joint->Distance > 0.f ? joint->Distance : current;
            def.enableLimit = joint->UseLimits;
            def.minLength = std::max( joint->LowerLimit, 0.f );
            def.maxLength = std::max( joint->UpperLimit, def.minLength );
            def.enableSpring = joint->UseSpring;
            def.hertz = joint->SpringFrequency;
            def.dampingRatio = joint->SpringDamping;
            created = b3CreateDistanceJoint( world, &def );
            break;
        }
        }
        if( b3Joint_IsValid( created ) && joint->BreakForce > 0.f )
        {
            b3Joint_SetForceThreshold( created, joint->BreakForce );
            b3Joint_SetTorqueThreshold( created, joint->BreakForce );
        }
        joint->m_joint = Pack( created );
    }
}


void PhysicsCore::SyncCharacterBody( CharacterController& InController, Entity& InEntity )
{
    const float half = std::max( InController.Height * 0.5f - InController.Radius, 0.f );
    uint64_t signature = Mix( Mix( 0xcc0ULL, Bits( InController.Radius ) ), Bits( half ) );
    signature = Mix( Mix( signature, InEntity.GetLayer() ), ProjectSettings::Get().GetCollisionMask( InEntity.GetLayer() ) );
    if( IsBody( InController.m_body ) && InController.m_bodySignature == signature )
    {
        return;
    }
    if( IsBody( InController.m_body ) )
    {
        b3DestroyBody( Body( InController.m_body ) );
    }
    // A kinematic capsule that follows the mover, so rigidbodies and queries see the character.
    b3BodyDef def = b3DefaultBodyDef();
    def.type = b3_kinematicBody;
    def.position = ToB3( InController.m_position );
    def.userData = UserDataFor( m_entityKeys, InEntity );
    const b3BodyId body = b3CreateBody( WorldId( m_world ), &def );
    b3ShapeDef shapeDef = b3DefaultShapeDef();
    shapeDef.userData = UserDataFor( m_entityKeys, InEntity );
    shapeDef.filter = FilterFor( InEntity );
    shapeDef.enableSensorEvents = true;
    const b3Capsule capsule{ b3Vec3{ 0.f, -half, 0.f }, b3Vec3{ 0.f, half, 0.f }, InController.Radius };
    b3CreateCapsuleShape( body, &shapeDef, &capsule );
    InController.m_body = Pack( body );
    InController.m_bodySignature = signature;
    m_characterBodies[InEntity.GetId().Value()] = InController.m_body;
}


void PhysicsCore::StepCharacters( float InDeltaSeconds )
{
    OPTICK_EVENT( "PhysicsCore::StepCharacters" );
    std::unordered_set<uint64_t> live;
    for( Entity& entity : GetEntities() )
    {
        CharacterController* controller = Enabled<CharacterController>( entity );
        if( !controller || !entity.IsActiveInHierarchy() )
        {
            if( controller && IsBody( controller->m_body ) )
            {
                b3DestroyBody( Body( controller->m_body ) );
                controller->m_body = 0;
            }
            continue;
        }
        StepCharacter( entity, *controller, InDeltaSeconds );
        live.insert( entity.GetId().Value() );
    }
    // Capsules whose entity was destroyed (or lost its controller) would otherwise stay in the
    // world as invisible colliders.
    for( auto it = m_characterBodies.begin(); it != m_characterBodies.end(); )
    {
        if( live.count( it->first ) == 0 )
        {
            if( IsBody( it->second ) )
            {
                b3DestroyBody( Body( it->second ) );
            }
            it = m_characterBodies.erase( it );
        }
        else
        {
            ++it;
        }
    }
}


void PhysicsCore::StepCharacter( Entity& entity, CharacterController& c, float InDeltaSeconds )
{
    const b3WorldId world = WorldId( m_world );
    const Vector3 gravity = FromB3( b3World_GetGravity( world ) );
    Transform& transform = entity.GetComponent<Transform>();
    const Vector3 transformCenter = transform.GetWorldPosition() - c.Center;
    if( !c.m_hasPosition || ( transformCenter - c.m_appliedCenter ).LengthSquared() > 1e-6f )
    {
        // First step, or something else moved the Transform: start from there.
        c.m_position = c.m_previousPosition = c.m_appliedCenter = transformCenter;
        c.m_hasPosition = true;
    }
    SyncCharacterBody( c, entity );
    const b3BodyId ownBody = Body( c.m_body );

    // Velocity: steer horizontally, fall, jump.
    const Vector3 desired = c.m_moveInput * c.MaxSpeed;
    Vector3 horizontal( c.m_velocity.x, 0.f, c.m_velocity.z );
    const float acceleration = c.Acceleration * ( c.m_grounded ? 1.f : c.AirControl ) * InDeltaSeconds;
    const Vector3 change = desired - horizontal;
    const float changeLength = change.Length();
    horizontal = changeLength <= acceleration || changeLength < 1e-6f ? desired : horizontal + change * ( acceleration / changeLength );
    float vertical = c.m_velocity.y;
    const float g = gravity.y * c.GravityScale;
    bool jumped = false;
    if( c.m_wantsJump && c.m_grounded )
    {
        vertical = std::sqrt( 2.f * std::abs( g ) * std::max( c.JumpHeight, 0.f ) );
        jumped = true;
    }
    else if( c.m_grounded && vertical < 0.f )
    {
        vertical = 0.f;
    }
    vertical += g * InDeltaSeconds;
    c.m_wantsJump = false;
    c.m_velocity = Vector3( horizontal.x, vertical, horizontal.z );

    // Mover: collide, solve against the contact planes, sweep, repeat.
    const float half = std::max( c.Height * 0.5f - c.Radius, 0.f );
    const b3Capsule mover{ b3Vec3{ 0.f, -half, 0.f }, b3Vec3{ 0.f, half, 0.f }, c.Radius };
    const b3QueryFilter filter = QueryFilterFor( ProjectSettings::Get().GetCollisionMask( entity.GetLayer() ) );
    struct MoverContext
    {
        b3BodyId Self;
        float MinGroundY;
        std::vector<b3CollisionPlane> Planes;
        bool Grounded = false;
        Vector3 GroundNormal = Vector3( 0.f, 1.f, 0.f );
        std::vector<b3ShapeId> Pushed;
        const PhysicsCore* Physics = nullptr;
        Vector3 Center;
        Vector3 Extents;
    } context{ ownBody, std::cos( c.SlopeLimit * kPi / 180.f ) };
    context.Physics = this;
    context.Center = c.m_position;
    context.Extents = Vector3( c.Radius, c.Height * 0.5f, c.Radius );
    auto ignoreSelf = []( b3ShapeId shape, void* ctx ) -> bool {
        const MoverContext* self = static_cast<const MoverContext*>( ctx );
        const uint64_t host = IdValueOf( self->Physics->m_entityKeys, b3Shape_GetUserData( shape ) );
        // Triggers never block a character (the plane collector skips them too): sweeping into
        // one used to stop the move at its surface, so characters crept through trigger volumes.
        return !B3_ID_EQUALS( b3Shape_GetBody( shape ), self->Self ) && !b3Shape_IsSensor( shape )
            && !self->Physics->FitsPortalPassage( host, self->Center, self->Extents );
    };
    auto collectPlanes = []( b3ShapeId shape, const b3PlaneResult* planes, int count, void* ctx ) -> bool {
        MoverContext* self = static_cast<MoverContext*>( ctx );
        const uint64_t host = IdValueOf( self->Physics->m_entityKeys, b3Shape_GetUserData( shape ) );
        if( B3_ID_EQUALS( b3Shape_GetBody( shape ), self->Self ) || b3Shape_IsSensor( shape )
            || self->Physics->FitsPortalPassage( host, self->Center, self->Extents ) )
        {
            return true;
        }
        for( int i = 0; i < count; ++i )
        {
            const b3Vec3 normal = planes[i].plane.normal;
            self->Planes.push_back( b3CollisionPlane{ planes[i].plane, FLT_MAX, 0.f, true } );
            if( normal.y >= self->MinGroundY )
            {
                self->Grounded = true;
                self->GroundNormal = Vector3( normal.x, normal.y, normal.z );
            }
        }
        if( b3Body_GetType( b3Shape_GetBody( shape ) ) == b3_dynamicBody )
        {
            self->Pushed.push_back( shape );
        }
        return true;
    };

    const Vector3 delta = c.m_velocity * InDeltaSeconds + c.m_pendingMove;
    const Vector3 intended = c.m_velocity;
    c.m_pendingMove = Vector3();
    b3Vec3 position = ToB3( c.m_position );
    const b3Vec3 target = b3Add( position, ToB3( delta ) );
    const bool wasGrounded = c.m_grounded;
    auto collideAt = [&]( b3Vec3 InPosition ) {
        context.Center = FromB3( InPosition );
        context.Planes.clear();
        context.Grounded = false;
        b3World_CollideMover( world, InPosition, &mover, filter, collectPlanes, &context );
    };
    for( int iteration = 0; iteration < 5; ++iteration )
    {
        collideAt( position );
        const b3PlaneSolverResult solved = b3SolvePlanes( b3Sub( target, position ), context.Planes.data(), static_cast<int>( context.Planes.size() ) );
        const float fraction = b3World_CastMover( world, position, &mover, solved.delta, filter, ignoreSelf, &context );
        const b3Vec3 step = b3MulSV( fraction, solved.delta );
        position = b3Add( position, step );
        if( b3Dot( step, step ) < 1e-8f )
        {
            break;
        }
    }

    // Contact state where we ended up: grounding, and velocity lost into walls / the floor.
    collideAt( position );
    bool grounded = context.Grounded && !jumped;
    if( !grounded && wasGrounded && !jumped && c.GroundSnap > 0.f && c.m_velocity.y <= 0.f )
    {
        // Stay on the ground over small drops and down slopes.
        const b3Vec3 down{ 0.f, -c.GroundSnap, 0.f };
        const float fraction = b3World_CastMover( world, position, &mover, down, filter, ignoreSelf, &context );
        if( fraction < 1.f )
        {
            position = b3MulAdd( position, fraction, down );
            collideAt( position );
            grounded = context.Grounded;
        }
    }
    c.m_velocity = FromB3( b3ClipVector( ToB3( c.m_velocity ), context.Planes.data(), static_cast<int>( context.Planes.size() ) ) );
    c.m_grounded = grounded;
    c.m_groundNormal = grounded ? context.GroundNormal : Vector3( 0.f, 1.f, 0.f );

    // Shove dynamic bodies we walked into (once each, along the intended horizontal velocity).
    if( c.PushStrength > 0.f && !context.Pushed.empty() )
    {
        const Vector3 push( intended.x, 0.f, intended.z );
        std::vector<b3BodyId> pushed;
        for( b3ShapeId shape : context.Pushed )
        {
            const b3BodyId other = b3Shape_GetBody( shape );
            if( std::any_of( pushed.begin(), pushed.end(), [other]( b3BodyId id ) { return B3_ID_EQUALS( id, other ); } ) )
            {
                continue;
            }
            pushed.push_back( other );
            b3Body_ApplyLinearImpulseToCenter( other, ToB3( push * ( c.PushStrength * InDeltaSeconds * b3Body_GetMass( other ) ) ), true );
        }
    }

    c.m_previousPosition = c.m_position;
    c.m_position = FromB3( position );
    b3WorldTransform bodyTarget{ position, b3Quat_identity };
    b3Body_SetTargetTransform( ownBody, bodyTarget, InDeltaSeconds, true );
}


void PhysicsCore::FixedUpdate( const UpdateContext& inUpdateContext )
{
    if( !m_simulating || m_world == 0 )
    {
        return;
    }
    OPTICK_CATEGORY( "PhysicsCore::FixedUpdate", Optick::Category::Physics );
    const float dt = inUpdateContext.GetFixedDeltaTime();
    {
        ME_STAT_SCOPE( "Physics Sync Bodies" );
        SyncBodies( dt );
    }
    // A failed required terrain stays inspectable while bodies wait instead of falling through it.
    if( !m_terrainShapesReady ) return;
    if( auto* terrain = GetWorld().GetCore<TerrainCore>(); terrain && !terrain->IsCollisionReady() ) return;
    SyncJoints();

    // Bodies whose Transform was moved by something else (scripts, the gizmo) follow it.
    {
    ME_STAT_SCOPE( "Physics Follow Transforms" );
    OPTICK_EVENT( "PhysicsCore::FollowTransforms" );
    for( auto& [id, record] : m_bodies )
    {
        if( !IsBody( record.Body ) || !record.Owner )
        {
            continue;
        }
        const b3BodyId body = Body( record.Body );
        Transform& transform = record.Owner->GetComponent<Transform>();
        const Vector3 position = transform.GetWorldPosition();
        const Quaternion rotation = transform.GetWorldRotation();
        const b3BodyType type = b3Body_GetType( body );
        Rigidbody* rigidbody = record.Owner->TryGetComponent<Rigidbody>();
        if( type == b3_kinematicBody )
        {
            Vector3 targetPosition = position;
            Quaternion targetRotation = rotation;
            if( rigidbody && rigidbody->m_hasPendingMove )
            {
                // The body glides there over this step; the Transform takes the new pose too.
                targetPosition = rigidbody->m_movePosition;
                targetRotation = rigidbody->m_moveRotation;
                rigidbody->m_hasPendingMove = false;
                transform.SetWorldPosition( targetPosition );
                transform.SetWorldRotation( targetRotation );
                targetPosition = transform.GetWorldPosition();
                targetRotation = transform.GetWorldRotation();
            }
            b3Body_SetTargetTransform( body, b3WorldTransform{ ToB3( targetPosition ), ToB3( targetRotation ) }, dt, true );
            record.AppliedPosition = targetPosition;
            record.AppliedRotation = targetRotation;
        }
        else if( !SamePose( position, rotation, record.AppliedPosition, record.AppliedRotation ) )
        {
            b3Body_SetTransform( body, ToB3( position ), ToB3( rotation ) );
            record.AppliedPosition = record.PreviousPosition = record.CurrentPosition = position;
            record.AppliedRotation = record.PreviousRotation = record.CurrentRotation = rotation;
        }
    }

    }

    {
        ME_STAT_SCOPE( "Physics Characters" );
        StepCharacters( dt );
    }

    std::optional<ScopedFrameStat> stepStat( std::in_place, "Physics Step" );
    const auto start = std::chrono::steady_clock::now();
    m_taskCount = 0;
    b3World_Step( WorldId( m_world ), dt, kSubSteps );
    m_lastStepMs = std::chrono::duration<float, std::milli>( std::chrono::steady_clock::now() - start ).count();
    ++m_simTick;
    stepStat.reset();

    ME_STAT_SCOPE( "Physics Read Back" );
    for( auto& [id, record] : m_bodies )
    {
        if( !IsBody( record.Body ) )
        {
            continue;
        }
        const b3BodyId body = Body( record.Body );
        if( b3Body_GetType( body ) != b3_dynamicBody )
        {
            continue;
        }
        const b3WorldTransform pose = b3Body_GetTransform( body );
        record.PreviousPosition = record.CurrentPosition;
        record.PreviousRotation = record.CurrentRotation;
        record.CurrentPosition = FromB3( pose.p );
        record.CurrentRotation = FromB3( pose.q );
    }

    ProcessEvents();
}


void PhysicsCore::ProcessEvents()
{
    World& world = GetWorld();
    const b3WorldId worldId = WorldId( m_world );
    auto entityOf = [&world, this]( b3ShapeId shape ) -> EntityHandle {
        return b3Shape_IsValid( shape ) ? EntityFromUserData( world, m_entityKeys, b3Shape_GetUserData( shape ) ) : EntityHandle();
    };

    const b3ContactEvents contacts = b3World_GetContactEvents( worldId );
    for( int i = 0; i < contacts.beginCount; ++i )
    {
        const b3ContactBeginTouchEvent& touch = contacts.beginEvents[i];
        CollisionEvent event;
        event.A = entityOf( touch.shapeIdA );
        event.B = entityOf( touch.shapeIdB );
        event.State = CollisionEvent::Phase::Enter;
        if( b3Contact_IsValid( touch.contactId ) )
        {
            const b3ContactData data = b3Contact_GetData( touch.contactId );
            if( data.manifoldCount > 0 && data.manifolds[0].pointCount > 0 )
            {
                const b3Vec3 center = b3Body_GetWorldCenter( b3Shape_GetBody( touch.shapeIdA ) );
                event.Point = FromB3( b3Add( center, data.manifolds[0].points[0].anchorA ) );
                event.Normal = FromB3( data.manifolds[0].normal );
            }
        }
        m_pendingEvents.push_back( event );
    }
    for( int i = 0; i < contacts.endCount; ++i )
    {
        CollisionEvent event;
        event.A = entityOf( contacts.endEvents[i].shapeIdA );
        event.B = entityOf( contacts.endEvents[i].shapeIdB );
        event.State = CollisionEvent::Phase::Exit;
        m_pendingEvents.push_back( event );
    }

    const b3SensorEvents sensors = b3World_GetSensorEvents( worldId );
    for( int i = 0; i < sensors.beginCount; ++i )
    {
        CollisionEvent event;
        event.A = entityOf( sensors.beginEvents[i].sensorShapeId );
        event.B = entityOf( sensors.beginEvents[i].visitorShapeId );
        event.State = CollisionEvent::Phase::Enter;
        event.IsTrigger = true;
        m_pendingEvents.push_back( event );
    }
    for( int i = 0; i < sensors.endCount; ++i )
    {
        CollisionEvent event;
        event.A = entityOf( sensors.endEvents[i].sensorShapeId );
        event.B = entityOf( sensors.endEvents[i].visitorShapeId );
        event.State = CollisionEvent::Phase::Exit;
        event.IsTrigger = true;
        m_pendingEvents.push_back( event );
    }

    // Joints pulled past their break force.
    const b3JointEvents joints = b3World_GetJointEvents( worldId );
    for( int i = 0; i < joints.count; ++i )
    {
        const b3JointId id = joints.jointEvents[i].jointId;
        EntityHandle owner = EntityFromUserData( world, m_entityKeys, joints.jointEvents[i].userData );
        if( owner )
        {
            if( PhysicsJoint* joint = owner->TryGetComponent<PhysicsJoint>(); joint && joint->m_joint == Pack( id ) )
            {
                joint->m_broken = true;
                joint->m_joint = 0;
            }
        }
        if( b3Joint_IsValid( id ) )
        {
            b3DestroyJoint( id, true );
        }
    }

    // Deliver after reading everything, so handlers can freely change the world. The delivery
    // buffer is a member swapped back afterwards, so neither vector reallocates every step.
    m_deliveringEvents.clear();
    m_deliveringEvents.swap( m_pendingEvents );
    for( CollisionEvent& event : m_deliveringEvents )
    {
        event.Source = &GetWorld();
        event.Fire();
    }
    m_deliveringEvents.clear();
    if( m_pendingEvents.capacity() < m_deliveringEvents.capacity() )
    {
        m_pendingEvents.swap( m_deliveringEvents );
    }
}


void PhysicsCore::WritePoses( float InAlpha )
{
    // Parents first: a dynamic body under another (a ragdoll's bones) is written after its parent
    // moved, so its world pose sticks (GAME-5).
    std::vector<std::pair<int, BodyRecord*>> dynamic;
    for( auto& [id, record] : m_bodies )
    {
        if( !IsBody( record.Body ) || !record.Owner || b3Body_GetType( Body( record.Body ) ) != b3_dynamicBody )
        {
            continue;
        }
        int depth = 0;
        for( Transform* parent = record.Owner->GetComponent<Transform>().GetParentTransform(); parent; parent = parent->GetParentTransform() )
        {
            ++depth;
        }
        dynamic.emplace_back( depth, &record );
    }
    std::stable_sort( dynamic.begin(), dynamic.end(), []( const auto& a, const auto& b ) { return a.first < b.first; } );
    for( auto& [depth, record] : dynamic )
    {
        Rigidbody* rigidbody = record->Owner->TryGetComponent<Rigidbody>();
        const bool interpolate = rigidbody && rigidbody->Interpolate;
        const Vector3 position = interpolate ? record->PreviousPosition + ( record->CurrentPosition - record->PreviousPosition ) * InAlpha : record->CurrentPosition;
        const Quaternion rotation = interpolate ? Nlerp( record->PreviousRotation, record->CurrentRotation, InAlpha ) : record->CurrentRotation;
        Transform& transform = record->Owner->GetComponent<Transform>();
        transform.SetWorldPosition( position );
        transform.SetWorldRotation( rotation );
    }
    // Read back once every write is done, so later comparisons see exactly what the Transforms hold.
    for( auto& [depth, record] : dynamic )
    {
        Transform& transform = record->Owner->GetComponent<Transform>();
        record->AppliedPosition = transform.GetWorldPosition();
        record->AppliedRotation = transform.GetWorldRotation();
    }

    for( Entity& entity : GetEntities() )
    {
        CharacterController* controller = Enabled<CharacterController>( entity );
        if( !controller || !controller->m_hasPosition )
        {
            continue;
        }
        const Vector3 center = controller->m_previousPosition + ( controller->m_position - controller->m_previousPosition ) * InAlpha;
        Transform& transform = entity.GetComponent<Transform>();
        transform.SetWorldPosition( center + controller->Center );
        // What the Transform now holds counts as ours (see StepCharacters).
        controller->m_appliedCenter = transform.GetWorldPosition() - controller->Center;
    }
}


void PhysicsCore::Update( const UpdateContext& inUpdateContext )
{
    if( m_world == 0 )
    {
        return;
    }
    OPTICK_CATEGORY( "PhysicsCore::Update", Optick::Category::Physics );
    if( m_simulating )
    {
        WritePoses( inUpdateContext.GetInterpolationAlpha() );
    }
    else
    {
        // Edit mode: bodies follow their Transforms, components and settings can change freely.
        SetGravity( ProjectSettings::Get().Gravity );
        SyncBodies();
        SyncJoints();
        for( auto& [id, record] : m_bodies )
        {
            if( !IsBody( record.Body ) || !record.Owner )
            {
                continue;
            }
            Transform& transform = record.Owner->GetComponent<Transform>();
            const Vector3 position = transform.GetWorldPosition();
            const Quaternion rotation = transform.GetWorldRotation();
            if( !SamePose( position, rotation, record.AppliedPosition, record.AppliedRotation ) )
            {
                b3Body_SetTransform( Body( record.Body ), ToB3( position ), ToB3( rotation ) );
                record.AppliedPosition = record.PreviousPosition = record.CurrentPosition = position;
                record.AppliedRotation = record.PreviousRotation = record.CurrentRotation = rotation;
            }
        }
    }

    if( DebugDrawEnabled )
    {
        b3DebugDraw draw = PhysicsDebugDraw::Make();
        b3World_Draw( WorldId( m_world ), &draw, ~0ull );
    }
}


bool PhysicsCore::HasPortalHost( uint64_t InHost ) const
{
    return std::any_of( m_portalPassages.begin(), m_portalPassages.end(),
        [InHost]( const PortalPassage& p ) { return p.Host == InHost; } );
}


bool PhysicsCore::FitsPortalPassage( uint64_t InHost, const Vector3& InCenter, const Vector3& InExtents ) const
{
    for( const PortalPassage& p : m_portalPassages )
    {
        if( p.Host != InHost ) continue;
        const Vector3 offset = InCenter - p.Center;
        const float side = offset.Dot( p.Normal );
        if( std::abs( side ) > p.Depth ) continue;
        // The upright character capsule's bounding extents can slightly overlap the authored
        // floor sill; the tolerance is local to the opening, never the whole collider.
        const float supportRight = AbsVector( p.Right ).Dot( InExtents );
        const float supportUp = AbsVector( p.Up ).Dot( InExtents );
        if( std::abs( offset.Dot( p.Right ) ) + supportRight <= p.HalfWidth + 0.05f
            && std::abs( offset.Dot( p.Up ) ) + supportUp <= p.HalfHeight + 0.15f ) return true;
    }
    return false;
}


void PhysicsCore::RefreshPortalContactFlags()
{
    for( auto& [id, record] : m_bodies )
        for( uint64_t packed : record.Shapes )
        {
            const b3ShapeId shape = Unpack<b3ShapeId>( packed );
            if( !b3Shape_IsValid( shape ) ) continue;
            const uint64_t host = IdValueOf( m_entityKeys, b3Shape_GetUserData( shape ) );
            const bool enabled = HasPortalHost( host );
            if( b3Shape_ArePreSolveEventsEnabled( shape ) == enabled ) continue;
            b3Shape_EnablePreSolveEvents( shape, enabled );
            if( enabled )
            {
                // Existing contacts cached their pre-solve flag when created. Refilter just this
                // host shape so a portal shot beneath a resting body takes effect next step.
                const b3Filter filter = b3Shape_GetFilter( shape );
                b3Filter empty = filter;
                empty.maskBits = 0;
                b3Shape_SetFilter( shape, empty, true );
                b3Shape_SetFilter( shape, filter, true );
            }
        }
}


bool PhysicsCore::SetPortalPassage( EntityHandle InPortal, EntityHandle InHost, const Vector3& InCenter,
    const Vector3& InRight, const Vector3& InUp, float InHalfWidth, float InHalfHeight, float InDepth )
{
    if( !InPortal || !InHost || InHalfWidth <= 0.f || InHalfHeight <= 0.f || InDepth <= 0.f ) return false;
    const Vector3 right = InRight.Normalized();
    Vector3 up = InUp - right * right.Dot( InUp );
    if( right.LengthSquared() < 0.9f || up.LengthSquared() < 1e-6f ) return false;
    up = up.Normalized();
    PortalPassage passage;
    passage.Portal = InPortal.GetID().Value();
    passage.Host = InHost.GetID().Value();
    passage.Center = InCenter;
    passage.Right = right;
    passage.Up = up;
    passage.Normal = right.Cross( up ).Normalized();
    passage.HalfWidth = InHalfWidth;
    passage.HalfHeight = InHalfHeight;
    passage.Depth = InDepth;
    auto existing = std::find_if( m_portalPassages.begin(), m_portalPassages.end(),
        [&passage]( const PortalPassage& p ) { return p.Portal == passage.Portal; } );
    if( existing == m_portalPassages.end() ) m_portalPassages.push_back( passage );
    else *existing = passage;
    RefreshPortalContactFlags();
    for( auto& [id, record] : m_bodies )
    {
        if( !IsBody( record.Body ) || b3Body_GetType( Body( record.Body ) ) != b3_dynamicBody ) continue;
        const Vector3 center = FromB3( b3Body_GetPosition( Body( record.Body ) ) );
        if( ( center - passage.Center ).LengthSquared() < passage.Depth * passage.Depth + InHalfWidth * InHalfWidth + InHalfHeight * InHalfHeight )
            b3Body_SetAwake( Body( record.Body ), true );
    }
    return true;
}


void PhysicsCore::ClearPortalPassage( EntityHandle InPortal )
{
    const uint64_t id = InPortal.GetID().Value();
    m_portalPassages.erase( std::remove_if( m_portalPassages.begin(), m_portalPassages.end(),
        [id]( const PortalPassage& p ) { return p.Portal == id; } ), m_portalPassages.end() );
    RefreshPortalContactFlags();
}


void PhysicsCore::SetGravity( const Vector3& InGravity )
{
    if( m_world != 0 )
    {
        b3World_SetGravity( WorldId( m_world ), ToB3( InGravity ) );
    }
}


Vector3 PhysicsCore::GetGravity() const
{
    return m_world != 0 ? FromB3( b3World_GetGravity( WorldId( m_world ) ) ) : ProjectSettings::Get().Gravity;
}


bool PhysicsCore::Raycast( const Vector3& InOrigin, const Vector3& InDirection, float InMaxDistance, RaycastHit& OutHit, uint32_t InLayerMask )
{
    if( m_world == 0 || InDirection.LengthSquared() < 1e-12f )
    {
        return false;
    }
    const Vector3 direction = InDirection.Normalized();
    // The closest hit that isn't a trigger (b3World_CastRayClosest would report triggers too).
    struct Context
    {
        bool Hit = false;
        b3ShapeId Shape;
        b3Pos Point;
        b3Vec3 Normal;
        float Fraction = 1.f;
    } context;
    b3World_CastRay( WorldId( m_world ), ToB3( InOrigin ), ToB3( direction * InMaxDistance ), QueryFilterFor( InLayerMask ),
        []( b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* ctx ) -> float {
            if( fraction == 0.f || b3Shape_IsSensor( shape ) )
            {
                return -1.f;   // starting inside the shape, or a trigger: ignore it
            }
            Context* self = static_cast<Context*>( ctx );
            self->Hit = true;
            self->Shape = shape;
            self->Point = point;
            self->Normal = normal;
            self->Fraction = fraction;
            return fraction;   // clip the ray: only closer hits from here on
        }, &context );
    if( !context.Hit )
    {
        return false;
    }
    OutHit.Entity = EntityFromUserData( GetWorld(), m_entityKeys, b3Shape_GetUserData( context.Shape ) );
    OutHit.Position = FromB3( context.Point );
    OutHit.Normal = FromB3( context.Normal );
    OutHit.Fraction = context.Fraction;
    OutHit.Distance = context.Fraction * InMaxDistance;
    return true;
}


bool PhysicsCore::Linecast( const Vector3& InStart, const Vector3& InEnd, RaycastHit& OutHit, uint32_t InLayerMask )
{
    const Vector3 delta = InEnd - InStart;
    return Raycast( InStart, delta, delta.Length(), OutHit, InLayerMask );
}


std::vector<RaycastHit> PhysicsCore::RaycastAll( const Vector3& InOrigin, const Vector3& InDirection, float InMaxDistance, uint32_t InLayerMask )
{
    struct Context
    {
        World* GameWorld;
        const PhysicsEntityKeys* Keys;
        float MaxDistance;
        std::vector<RaycastHit> Hits;
    } context{ &GetWorld(), &m_entityKeys, InMaxDistance, {} };
    if( m_world == 0 || InDirection.LengthSquared() < 1e-12f )
    {
        return {};
    }
    const Vector3 direction = InDirection.Normalized();
    b3World_CastRay( WorldId( m_world ), ToB3( InOrigin ), ToB3( direction * InMaxDistance ), QueryFilterFor( InLayerMask ),
        []( b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* ctx ) -> float {
            if( b3Shape_IsSensor( shape ) )
            {
                return -1.f;   // triggers don't block queries
            }
            Context* self = static_cast<Context*>( ctx );
            RaycastHit hit;
            hit.Entity = EntityFromUserData( *self->GameWorld, *self->Keys, b3Shape_GetUserData( shape ) );
            hit.Position = FromB3( point );
            hit.Normal = FromB3( normal );
            hit.Fraction = fraction;
            hit.Distance = fraction * self->MaxDistance;
            self->Hits.push_back( hit );
            return 1.f;
        }, &context );
    std::sort( context.Hits.begin(), context.Hits.end(), []( const RaycastHit& a, const RaycastHit& b ) { return a.Distance < b.Distance; } );
    return context.Hits;
}


bool PhysicsCore::SphereCast( const Vector3& InOrigin, float InRadius, const Vector3& InDirection, float InMaxDistance, RaycastHit& OutHit, uint32_t InLayerMask )
{
    if( m_world == 0 || InDirection.LengthSquared() < 1e-12f )
    {
        return false;
    }
    struct Context
    {
        World* GameWorld;
        const PhysicsEntityKeys* Keys;
        float MaxDistance;
        bool Hit = false;
        RaycastHit Result;
    } context{ &GetWorld(), &m_entityKeys, InMaxDistance };
    const b3Vec3 center{ 0.f, 0.f, 0.f };
    const b3ShapeProxy proxy{ &center, 1, InRadius };
    b3World_CastShape( WorldId( m_world ), ToB3( InOrigin ), &proxy, ToB3( InDirection.Normalized() * InMaxDistance ), QueryFilterFor( InLayerMask ),
        []( b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* ctx ) -> float {
            if( b3Shape_IsSensor( shape ) )
            {
                return -1.f;
            }
            Context* self = static_cast<Context*>( ctx );
            self->Hit = true;
            self->Result.Entity = EntityFromUserData( *self->GameWorld, *self->Keys, b3Shape_GetUserData( shape ) );
            self->Result.Position = FromB3( point );
            self->Result.Normal = FromB3( normal );
            self->Result.Fraction = fraction;
            self->Result.Distance = fraction * self->MaxDistance;
            return fraction;   // keep the closest
        }, &context );
    if( context.Hit )
    {
        OutHit = context.Result;
    }
    return context.Hit;
}


std::vector<EntityHandle> PhysicsCore::OverlapSphere( const Vector3& InCenter, float InRadius, uint32_t InLayerMask )
{
    std::vector<EntityHandle> results;
    if( m_world == 0 )
    {
        return results;
    }
    struct Context
    {
        World* GameWorld;
        const PhysicsEntityKeys* Keys;
        std::vector<EntityHandle>* Results;
    } context{ &GetWorld(), &m_entityKeys, &results };
    const b3Vec3 center{ 0.f, 0.f, 0.f };
    const b3ShapeProxy proxy{ &center, 1, InRadius };
    b3World_OverlapShape( WorldId( m_world ), ToB3( InCenter ), &proxy, QueryFilterFor( InLayerMask ),
        []( b3ShapeId shape, void* ctx ) -> bool {
            if( b3Shape_IsSensor( shape ) )
            {
                return true;   // skip triggers, keep looking
            }
            Context* self = static_cast<Context*>( ctx );
            EntityHandle entity = EntityFromUserData( *self->GameWorld, *self->Keys, b3Shape_GetUserData( shape ) );
            if( entity && std::find( self->Results->begin(), self->Results->end(), entity ) == self->Results->end() )
            {
                self->Results->push_back( entity );
            }
            return true;
        }, &context );
    return results;
}


std::vector<EntityHandle> PhysicsCore::OverlapBox( const Vector3& InCenter, const Vector3& InHalfExtents, const Quaternion& InRotation, uint32_t InLayerMask )
{
    std::vector<EntityHandle> results;
    if( m_world == 0 )
    {
        return results;
    }
    struct Context
    {
        World* GameWorld;
        const PhysicsEntityKeys* Keys;
        std::vector<EntityHandle>* Results;
    } context{ &GetWorld(), &m_entityKeys, &results };
    b3Vec3 corners[8];
    const b3Quat rotation = ToB3( InRotation );
    for( int i = 0; i < 8; ++i )
    {
        corners[i] = b3RotateVector( rotation, b3Vec3{ ( i & 1 ) ? InHalfExtents.x : -InHalfExtents.x, ( i & 2 ) ? InHalfExtents.y : -InHalfExtents.y, ( i & 4 ) ? InHalfExtents.z : -InHalfExtents.z } );
    }
    const b3ShapeProxy proxy{ corners, 8, 0.f };
    b3World_OverlapShape( WorldId( m_world ), ToB3( InCenter ), &proxy, QueryFilterFor( InLayerMask ),
        []( b3ShapeId shape, void* ctx ) -> bool {
            if( b3Shape_IsSensor( shape ) )
            {
                return true;   // skip triggers, keep looking
            }
            Context* self = static_cast<Context*>( ctx );
            EntityHandle entity = EntityFromUserData( *self->GameWorld, *self->Keys, b3Shape_GetUserData( shape ) );
            if( entity && std::find( self->Results->begin(), self->Results->end(), entity ) == self->Results->end() )
            {
                self->Results->push_back( entity );
            }
            return true;
        }, &context );
    return results;
}


#if USING( ME_EDITOR )
void PhysicsCore::OnEditorInspect()
{
    Base::OnEditorInspect();
    HavanaUtils::Label( "Bodies" );
    ImGui::Text( "%zu (%s)", m_bodies.size(), m_simulating ? "simulating" : "edit mode" );
    if( m_world != 0 )
    {
        const b3Counters counters = b3World_GetCounters( WorldId( m_world ) );
        HavanaUtils::Label( "Shapes / Contacts" );
        ImGui::Text( "%d / %d", counters.shapeCount, counters.contactCount );
        HavanaUtils::Label( "Awake Bodies" );
        ImGui::Text( "%d", b3World_GetAwakeBodyCount( WorldId( m_world ) ) );
    }
    HavanaUtils::Label( "Step" );
    ImGui::Text( "%.2f ms", m_lastStepMs );
    HavanaUtils::Label( "Draw Physics" );
    ImGui::Checkbox( "##DrawPhysics", &DebugDrawEnabled );
    Vector3 gravity = GetGravity();
    HavanaUtils::Label( "Gravity" );
    if( HavanaUtils::DragAxes( "##Gravity", &gravity.x, 3, 0.05f, "%.2f" ) )
    {
        SetGravity( gravity );
    }
}
#endif
