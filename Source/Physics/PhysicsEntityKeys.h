#pragma once
// Internal: the 32-bit keys the physics cores store in Box2D / Box3D user data.
//
// The physics libraries hand back a void* per shape, body and joint. An EntityID is 64 bits (slot
// index + generation), which a 32-bit pointer (wasm32) cannot carry: the generation would be cut
// off and every contact, trigger and raycast lookup would miss. So the user data holds a key that
// always fits in 32 bits:
//
//   bits 0-23   the entity's slot index plus one (0 stays "no entity"; slots past 2^24 - 2 get none)
//   bits 24-31  the low 8 bits of the entity's generation (a tag)
//
// Each core keeps the full generation each slot had when it last handed out a key for it, and
// Resolve rebuilds the id from the two. A stale key, its entity destroyed, resolves to the old id
// (World::GetEntity rejects it) while the slot has not been registered again, and to nothing once
// it has: the tag no longer matches the slot's generation, so a leftover shape of a destroyed
// entity never names the newer entity in its slot. That would take the slot's generation to move
// on by a multiple of 256 while the leftover lives, and a generation moves at most once per
// World::Simulate.
//
// Register is main-thread only (body / shape / joint creation). Resolve only reads, so the
// physics step's worker callbacks (pre-solve) may call it while no Register runs.
#include "ECS/EntityID.h"
#include <cstdint>
#include <vector>

class PhysicsEntityKeys
{
public:
    static constexpr uint32_t kNone = 0;

    static constexpr uint32_t kIndexBits = 24;
    static constexpr uint32_t kIndexMask = ( 1u << kIndexBits ) - 1u;

    // The key for this entity (kNone for a null id, or a slot index past the key's range),
    // remembering its generation.
    uint32_t Register( const EntityID& InId )
    {
        if( InId.IsNull() || InId.Index >= kIndexMask )
        {
            return kNone;
        }
        if( InId.Index >= m_generations.size() )
        {
            m_generations.resize( static_cast<std::size_t>( InId.Index ) + 1, 0 );
        }
        m_generations[InId.Index] = InId.Generation;
        return ( ( InId.Generation & 0xFFu ) << kIndexBits ) | ( InId.Index + 1 );
    }

    // The full id behind a key; a null id for kNone, a key never registered, or a key whose slot
    // was registered since for a newer entity.
    EntityID Resolve( uint32_t InKey ) const
    {
        const uint32_t slot = InKey & kIndexMask;
        if( slot == 0 || slot - 1 >= m_generations.size() )
        {
            return EntityID();
        }
        const uint32_t generation = m_generations[slot - 1];
        if( ( generation & 0xFFu ) != ( InKey >> kIndexBits ) )
        {
            return EntityID();
        }
        return EntityID( slot - 1, generation );
    }

    void Clear()
    {
        m_generations.clear();
    }

    // The key carried in a user-data pointer: the integer value of the pointer, which fits on
    // 32-bit targets too.
    static void* ToUserData( uint32_t InKey )
    {
        return reinterpret_cast<void*>( static_cast<uintptr_t>( InKey ) );
    }

    static uint32_t FromUserData( const void* InUserData )
    {
        return static_cast<uint32_t>( reinterpret_cast<uintptr_t>( InUserData ) );
    }

private:
    std::vector<uint32_t> m_generations;   // by slot index
};
