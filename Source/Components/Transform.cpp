#include "PCH.h"
#include "Transform.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include <glm/gtc/type_ptr.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/quaternion.hpp>
#include <algorithm>
#include <unordered_map>
#include <atomic>
#include "Jobs/JobSystem.h"


namespace
{
    // Set whenever any transform becomes dirty; lets UpdateAll skip fully static frames.
    std::atomic<bool> s_anyTransformDirty{ true };
    // Moves whenever a transform is made, destroyed or reparented: the set of root transforms may
    // have changed, so UpdateAll's list of each world's roots is found again.
    std::atomic<uint64_t> s_hierarchyEpoch{ 1 };

    void HierarchyChanged()
    {
        s_hierarchyEpoch.fetch_add( 1, std::memory_order_relaxed );
    }
}

ME_REFLECT_BEGIN( Transform )
    ME_FIELD_NAMED( LocalPosition, "Position" ).Speed( 0.1f ).Unit( Reflection::Unit::Meters );
    ME_FIELD_NAMED( LocalRotation, "Rotation" ).Unit( Reflection::Unit::Degrees );
    ME_FIELD_NAMED( LocalScale, "Scale" ).Speed( 0.05f ).Unit( Reflection::Unit::Multiplier );
ME_REFLECT_END()


Transform::Transform()
    : Component( "Transform" )
    , LocalPosition( 0.f, 0.f, 0.f )
    , LocalScale( 1.0f, 1.0f, 1.0f )
{
    s_anyTransformDirty.store( true, std::memory_order_relaxed );
    HierarchyChanged();
}


Transform::Transform( const std::string& TransformName )
    : Component( "Transform" )
    , LocalPosition( 0.f, 0.f, 0.f )
    , LocalScale( 1.0f, 1.0f, 1.0f )
    , m_pendingName( TransformName )
{
    s_anyTransformDirty.store( true, std::memory_order_relaxed );
    HierarchyChanged();
}


Transform::~Transform()
{
    // Hierarchy links are torn down in OnDestroy, which the World always calls (children first)
    // before destroying a transform. Touching other transforms here would be unsafe during
    // whole-pool teardown.
    HierarchyChanged();
}


void Transform::Init()
{
    if( !m_pendingName.empty() )
    {
        SetName( m_pendingName );
        m_pendingName.clear();
    }
}


void Transform::OnDestroy()
{
    HierarchyChanged();
    if( m_parent )
    {
        auto& siblings = m_parent->m_children;
        siblings.erase( std::remove( siblings.begin(), siblings.end(), this ), siblings.end() );
        m_parent = nullptr;
    }

    World* world = Parent.GetWorld();
    for( Transform* child : m_children )
    {
        child->m_parent = nullptr;
        child->MarkDirty();
        if( world )
        {
            world->MarkEntityDirty( child->Parent.GetID() );
        }
    }
    m_children.clear();
}


void Transform::OnPropertyChanged( const std::string& InFieldName )
{
    MarkDirty();
}

// ------------------------------------------------------------------------------------------------
// Local space
// ------------------------------------------------------------------------------------------------

const Vector3& Transform::GetPosition() const
{
    return LocalPosition;
}


void Transform::SetPosition( const Vector3& NewPosition )
{
    LocalPosition = NewPosition;
    MarkDirty();
}


const Quaternion& Transform::GetRotation() const
{
    return LocalRotation;
}


void Transform::SetRotation( const Quaternion& InRotation )
{
    LocalRotation = InRotation;
    MarkDirty();
}


void Transform::SetRotation( const Vector3& euler )
{
    LocalRotation = Quaternion::FromEulerDegrees( euler );
    MarkDirty();
}


Vector3 Transform::GetRotationEuler() const
{
    return Quaternion::ToEulerAngles( LocalRotation );
}


const Vector3& Transform::GetScale() const
{
    return LocalScale;
}


void Transform::SetScale( const Vector3& NewScale )
{
    if( NewScale.IsZero() )
    {
        return;
    }
    LocalScale = NewScale;
    MarkDirty();
}


void Transform::SetScale( float NewScale )
{
    SetScale( Vector3( NewScale ) );
}

// ------------------------------------------------------------------------------------------------
// World space
// ------------------------------------------------------------------------------------------------

Vector3 Transform::GetWorldPosition()
{
    return GetLocalToWorldMatrix().GetPosition();
}


void Transform::SetWorldPosition( const Vector3& NewPosition )
{
    SetPosition( m_parent ? m_parent->GetWorldToLocalMatrix().TransformPoint( NewPosition ) : NewPosition );
}


Quaternion Transform::GetWorldRotation()
{
    return m_parent ? m_parent->GetWorldRotation() * LocalRotation : LocalRotation;
}


void Transform::SetWorldRotation( const Quaternion& inRotation )
{
    SetRotation( m_parent ? m_parent->GetWorldRotation().Inverse() * inRotation : inRotation );
}


Vector3 Transform::GetWorldRotationEuler()
{
    return Quaternion::ToEulerAngles( GetWorldRotation() );
}


Vector3 Transform::GetWorldScale()
{
    const glm::mat4& world = GetLocalToWorldMatrix().GetInternalMatrix();
    return Vector3( glm::length( glm::vec3( world[0] ) ), glm::length( glm::vec3( world[1] ) ), glm::length( glm::vec3( world[2] ) ) );
}


void Transform::SetWorldMatrix( const Matrix4& NewWorld )
{
    const glm::mat4 local = m_parent ? glm::inverse( m_parent->GetLocalToWorldMatrix().GetInternalMatrix() ) * NewWorld.GetInternalMatrix() : NewWorld.GetInternalMatrix();

    glm::vec3 scale;
    glm::quat rotation;
    glm::vec3 translation;
    glm::vec3 skew;
    glm::vec4 perspective;
    if( glm::decompose( local, scale, rotation, translation, skew, perspective ) )
    {
        LocalPosition = Vector3( translation );
        LocalRotation = Quaternion( glm::normalize( rotation ) );
        LocalScale = Vector3( scale );
        MarkDirty();
    }
}


Vector3 Transform::Front()
{
    return GetWorldRotation().Rotate( Vector3::Front );
}


Vector3 Transform::Up()
{
    return GetWorldRotation().Rotate( Vector3::Up );
}


Vector3 Transform::Right()
{
    return GetWorldRotation().Rotate( Vector3::Right );
}


void Transform::LookAt( const Vector3& InWorldTarget, const Vector3& InUp )
{
    LookDirection( InWorldTarget - GetWorldPosition(), InUp );
}


void Transform::LookDirection( const Vector3& InDirection, const Vector3& InUp )
{
    if( InDirection.IsZero() )
    {
        return;
    }
    SetWorldRotation( Quaternion::LookRotation( InDirection, InUp ) );
}


void Transform::Translate( const Vector3& InDelta, TransformSpace InSpace )
{
    if( InDelta.IsZero() )
    {
        return;
    }
    const Vector3 worldDelta = InSpace == TransformSpace::World ? InDelta : GetWorldRotation().Rotate( InDelta );
    SetWorldPosition( GetWorldPosition() + worldDelta );
}


void Transform::Rotate( const Vector3& inDegrees, TransformSpace inRelativeTo )
{
    const Quaternion delta = Quaternion::FromEulerDegrees( inDegrees );
    if( inRelativeTo == TransformSpace::World )
    {
        SetWorldRotation( delta * GetWorldRotation() );
    }
    else
    {
        SetRotation( LocalRotation * delta );
    }
}


Vector3 Transform::TransformPoint( const Vector3& InLocalPoint )
{
    return GetLocalToWorldMatrix().TransformPoint( InLocalPoint );
}


Vector3 Transform::TransformDirection( const Vector3& InLocalDirection )
{
    return GetWorldRotation().Rotate( InLocalDirection );
}


Vector3 Transform::InverseTransformPoint( const Vector3& InWorldPoint )
{
    return GetWorldToLocalMatrix().TransformPoint( InWorldPoint );
}


Vector3 Transform::InverseTransformDirection( const Vector3& InWorldDirection )
{
    return GetWorldRotation().Inverse().Rotate( InWorldDirection );
}


void Transform::Reset()
{
    LocalPosition = Vector3();
    LocalRotation = Quaternion::Identity;
    LocalScale = Vector3( 1.f );
    MarkDirty();
}

// ------------------------------------------------------------------------------------------------
// Hierarchy
// ------------------------------------------------------------------------------------------------

void Transform::SetParent( Transform& NewParent, bool keepWorldTransform )
{
    if( &NewParent == this || NewParent.IsDescendantOf( *this ) )
    {
        BRUH( "Transform::SetParent: refusing to create a cycle in the hierarchy." );
        return;
    }
    if( m_parent == &NewParent )
    {
        return;
    }

    const Matrix4 worldBefore = keepWorldTransform ? GetLocalToWorldMatrix() : Matrix4();
    if( m_parent )
    {
        auto& siblings = m_parent->m_children;
        siblings.erase( std::remove( siblings.begin(), siblings.end(), this ), siblings.end() );
    }

    m_parent = &NewParent;
    NewParent.m_children.push_back( this );
    HierarchyChanged();

    if( keepWorldTransform )
    {
        SetWorldMatrix( worldBefore );
    }
    MarkDirty();
    // This subtree is dirty now; the branch it joined has to say so (MarkDirty's own walk up stops
    // at this transform when it was flagged already, as a new one is).
    NewParent.FlagDirtyAbove();

    if( World* world = Parent.GetWorld() )
    {
        world->MarkEntityDirty( Parent.GetID() );
    }
}


void Transform::DetachFromParent( bool keepWorldTransform )
{
    if( !m_parent )
    {
        return;
    }

    const Matrix4 worldBefore = keepWorldTransform ? GetLocalToWorldMatrix() : Matrix4();
    auto& siblings = m_parent->m_children;
    siblings.erase( std::remove( siblings.begin(), siblings.end(), this ), siblings.end() );
    m_parent = nullptr;
    HierarchyChanged();

    if( keepWorldTransform )
    {
        SetWorldMatrix( worldBefore );
    }
    MarkDirty();

    if( World* world = Parent.GetWorld() )
    {
        world->MarkEntityDirty( Parent.GetID() );
    }
}


void Transform::RemoveChild( Transform* TargetTransform )
{
    if( TargetTransform && TargetTransform->m_parent == this )
    {
        TargetTransform->DetachFromParent( false );
    }
}


Transform* Transform::GetParentTransform() const
{
    return m_parent;
}


const std::vector<Transform*>& Transform::GetChildren() const
{
    return m_children;
}


Transform* Transform::GetChildByName( const std::string& inName ) const
{
    for( Transform* child : m_children )
    {
        if( child->GetName() == inName )
        {
            return child;
        }
    }
    return nullptr;
}


Transform* Transform::FindDescendantByName( const std::string& inName ) const
{
    for( Transform* child : m_children )
    {
        if( child->GetName() == inName )
        {
            return child;
        }
        if( Transform* found = child->FindDescendantByName( inName ) )
        {
            return found;
        }
    }
    return nullptr;
}


bool Transform::IsDescendantOf( const Transform& InAncestor ) const
{
    for( const Transform* node = m_parent; node; node = node->m_parent )
    {
        if( node == &InAncestor )
        {
            return true;
        }
    }
    return false;
}


size_t Transform::GetSiblingIndex() const
{
    if( !m_parent )
    {
        return 0;
    }
    const auto& siblings = m_parent->m_children;
    return static_cast<size_t>( std::find( siblings.begin(), siblings.end(), this ) - siblings.begin() );
}


void Transform::SetSiblingIndex( size_t InIndex )
{
    if( !m_parent )
    {
        return;
    }
    auto& siblings = m_parent->m_children;
    siblings.erase( std::remove( siblings.begin(), siblings.end(), this ), siblings.end() );
    InIndex = std::min( InIndex, siblings.size() );
    siblings.insert( siblings.begin() + static_cast<std::ptrdiff_t>( InIndex ), this );
}

// ------------------------------------------------------------------------------------------------
// Matrices
// ------------------------------------------------------------------------------------------------

void Transform::FlagDirtyAbove()
{
    for( Transform* node = this; node && !node->m_dirtyBelow.load( std::memory_order_relaxed ); node = node->m_parent )
    {
        node->m_dirtyBelow.store( true, std::memory_order_relaxed );
    }
}


void Transform::MarkDirty()
{
    m_isInverseDirty = true;
    // Before the children: each of theirs then stops here.
    FlagDirtyAbove();
    if( m_isWorldDirty )
    {
        // Descendants of a dirty transform are always dirty already.
        return;
    }
    m_isWorldDirty = true;
    s_anyTransformDirty.store( true, std::memory_order_relaxed );
    if( m_dirtySignal )
    {
        m_dirtySignal->store( true, std::memory_order_relaxed );
    }
    for( Transform* child : m_children )
    {
        child->MarkDirty();
    }
}


bool Transform::IsDirty() const
{
    return m_isWorldDirty;
}


Matrix4 Transform::GetLocalMatrix() const
{
    // T * R * S written out: the rotation's columns scaled, and the translation in the last
    // column. The same values as multiplying the three matrices (those products only add zeros
    // and multiply by one), for a third of the arithmetic: every transform that moves pays this.
    const glm::mat3 rotation = glm::mat3_cast( LocalRotation.InternalQuat );
    const glm::vec3& scale = LocalScale.InternalVector;
    return Matrix4( glm::mat4(
        glm::vec4( rotation[0] * scale.x, 0.f ),
        glm::vec4( rotation[1] * scale.y, 0.f ),
        glm::vec4( rotation[2] * scale.z, 0.f ),
        glm::vec4( LocalPosition.InternalVector, 1.f ) ) );
}


const Matrix4& Transform::GetLocalToWorldMatrix()
{
    if( m_isWorldDirty )
    {
        const glm::mat4 local = GetLocalMatrix().GetInternalMatrix();
        LocalToWorldMatrix = m_parent ? Matrix4( m_parent->GetLocalToWorldMatrix().GetInternalMatrix() * local ) : Matrix4( local );
        m_isWorldDirty = false;
    }
    return LocalToWorldMatrix;
}


const Matrix4& Transform::GetMatrix()
{
    return GetLocalToWorldMatrix();
}


const Matrix4& Transform::GetWorldToLocalMatrix()
{
    if( m_isInverseDirty || m_isWorldDirty )
    {
        WorldToLocalMatrix = GetLocalToWorldMatrix().Inverse();
        m_isInverseDirty = false;
    }
    return WorldToLocalMatrix;
}


void Transform::UpdateSubtree( Transform& InTransform, bool InParentChanged )
{
    // Parents are always clean before their children are visited. A transform whose parent
    // changed is dirty already (marking a transform marks everything below it).
    const bool changed = InParentChanged || InTransform.m_isWorldDirty;
    if( changed )
    {
        InTransform.GetLocalToWorldMatrix();
    }
    InTransform.m_dirtyBelow.store( false, std::memory_order_relaxed );
    for( Transform* child : InTransform.m_children )
    {
        // A child that isn't flagged has nothing dirty under it: its whole branch is skipped.
        if( changed || child->m_dirtyBelow.load( std::memory_order_relaxed ) )
        {
            UpdateSubtree( *child, changed );
        }
    }
}


void Transform::UpdateAll( World& InWorld )
{
    OPTICK_EVENT( "Transform::UpdateAll" );
    if( !s_anyTransformDirty.exchange( false, std::memory_order_acq_rel ) )
    {
        return;
    }

    // Each world's root transforms, found again only when the hierarchy changed somewhere: the
    // scan is the whole pool.
    struct RootCache
    {
        std::vector<Transform*> Roots;
        uint64_t Epoch = 0;
    };
    static std::unordered_map<const World*, RootCache> s_roots;
    RootCache& cache = s_roots[&InWorld];
    const uint64_t epoch = s_hierarchyEpoch.load( std::memory_order_relaxed );
    if( cache.Epoch != epoch )
    {
        cache.Epoch = epoch;
        cache.Roots.clear();
        InWorld.GetComponentPool<Transform>().ForEach( [&cache]( uint32_t, Transform& transform ) {
            if( !transform.m_parent )
            {
                cache.Roots.push_back( &transform );
            }
        } );
    }

    struct Pending
    {
        Transform* Node;
        bool ParentChanged;
    };

    // Walk down from the roots one level at a time (serially), along flagged branches only, until
    // there are enough independent subtrees to keep every thread busy, then finish each subtree on
    // its own thread. Deep scenes with a single root still parallelize this way.
    std::vector<Pending> frontier;
    for( Transform* root : cache.Roots )
    {
        if( root->m_dirtyBelow.load( std::memory_order_relaxed ) )
        {
            frontier.push_back( { root, false } );
        }
    }

    Jobs::JobSystem& jobs = Jobs::JobSystem::Get();
    const size_t targetSubtrees = static_cast<size_t>( jobs.GetThreadCount() ) * 4;
    std::vector<Pending> next;
    while( !frontier.empty() && frontier.size() < targetSubtrees )
    {
        next.clear();
        for( const Pending& pending : frontier )
        {
            const bool changed = pending.ParentChanged || pending.Node->m_isWorldDirty;
            if( changed )
            {
                pending.Node->GetLocalToWorldMatrix();
            }
            pending.Node->m_dirtyBelow.store( false, std::memory_order_relaxed );
            for( Transform* child : pending.Node->m_children )
            {
                if( changed || child->m_dirtyBelow.load( std::memory_order_relaxed ) )
                {
                    next.push_back( { child, changed } );
                }
            }
        }
        frontier.swap( next );
    }

    // A handful of subtrees isn't worth a job each: the walk is over in the time it takes to wake one.
    jobs.ParallelFor( "Transform::UpdateAll", static_cast<uint32_t>( frontier.size() ), 4, [&frontier]( uint32_t begin, uint32_t end ) {
        for( uint32_t i = begin; i < end; ++i )
        {
            UpdateSubtree( *frontier[i].Node, frontier[i].ParentChanged );
        }
    } );
}

// ------------------------------------------------------------------------------------------------
// Naming / serialization
// ------------------------------------------------------------------------------------------------

const std::string& Transform::GetName() const
{
    if( Entity* entity = Parent.Get() )
    {
        return entity->GetName();
    }
    return m_pendingName;
}


void Transform::SetName( const std::string& name )
{
    if( Entity* entity = Parent.Get() )
    {
        entity->SetName( name );
    }
    else
    {
        m_pendingName = name;
    }
}


void Transform::OnSerialize( json& outJson )
{
    Reflection::ToJson( StaticType(), this, outJson );
}


void Transform::OnDeserialize( const json& inJson )
{
    // Scenes saved before scene format v2 store rotation as Euler degrees.
    auto rotation = inJson.find( "Rotation" );
    if( rotation != inJson.end() && rotation->is_array() && rotation->size() == 3 )
    {
        json withoutRotation = inJson;
        withoutRotation.erase( "Rotation" );
        Reflection::FromJson( StaticType(), this, withoutRotation );
        LocalRotation = Quaternion::FromEulerDegrees( Vector3( ( *rotation )[0].get<float>(), ( *rotation )[1].get<float>(), ( *rotation )[2].get<float>() ) );
    }
    else
    {
        Reflection::FromJson( StaticType(), this, inJson );
    }
    MarkDirty();
}

#if USING( ME_EDITOR )

void Transform::OnEditorInspect()
{
    // Local position/rotation/scale are drawn from reflection; this adds world-space editing.
    if( !ImGui::TreeNodeEx( "World Space", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding ) )
    {
        return;
    }

    Vector3 WorldPos = GetWorldPosition();
    if( HavanaUtils::EditableVector3( "World Position", WorldPos ) )
    {
        SetWorldPosition( WorldPos );
    }

    Vector3 OldWorldRotation = GetWorldRotationEuler();
    if( HavanaUtils::EditableVector3( "World Rotation", OldWorldRotation ) )
    {
        SetWorldRotation( Quaternion::FromEulerDegrees( OldWorldRotation ) );
    }

    ImGui::TreePop();
}

#endif


TransformHandle::TransformHandle( Transform* InTransform )
    : m_entity( InTransform ? InTransform->Parent : EntityHandle() )
{
}


Transform* TransformHandle::Get() const
{
    Entity* entity = m_entity.Get();
    return entity ? entity->TryGetComponent<Transform>() : nullptr;
}
