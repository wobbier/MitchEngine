#include "PCH.h"
#include "Net/NetClock.h"
#include <algorithm>
#include <cmath>


NetClock::NetClock( const NetClockSettings& InSettings )
    : m_settings( InSettings )
    , m_target( InSettings.TargetSlack )
    , m_grown( InSettings.TargetSlack )
    , m_floor( InSettings.MinSlack )
    , m_jitterFloor( InSettings.MinSlack )
{
}


uint32_t NetClock::TakeTick()
{
    // No usable report for a while (the downlink is out, the uplink is stalled, a resync's
    // cooldown): stop steering on the last one, and don't count the time as clean.
    const bool quiet = m_heard && ++m_quietTicks > m_settings.QuietTicks;
    if( quiet )
    {
        m_dilation = 0.f;
    }
    if( m_settings.AdaptiveSlack && !quiet )
    {
        // A clean run eases the target down: a quarter tick a second after ShrinkAfterSeconds.
        const uint32_t perSecond = static_cast<uint32_t>( std::max( 1.0, std::round( 1.0 / m_settings.TickSeconds ) ) );
        const uint32_t after = static_cast<uint32_t>( m_settings.ShrinkAfterSeconds * perSecond );
        if( ++m_cleanTicks > after && ( m_cleanTicks - after ) % perSecond == 0 && m_grown > m_floor )
        {
            m_grown = std::max( m_floor, m_grown - m_settings.ShrinkPerSecond );
        }
        // The floor above the jitter (a peak, a spike's or a step's deviation): held, then eased down
        // fast. Dilation follows at 3 ticks a second, so the buffer is back about a second after.
        const uint32_t hold = static_cast<uint32_t>( std::max( 0.0, std::round( m_settings.FloorHoldSeconds / m_settings.TickSeconds ) ) );
        if( m_floor > m_jitterFloor && m_floorHeldTicks >= hold )
        {
            m_floor = std::max( m_jitterFloor, m_floor - m_settings.FloorShrinkPerSecond * static_cast<float>( m_settings.TickSeconds ) );
        }
        m_target = std::max( m_grown, m_floor );
    }
    // The hold is time since the jitter last reached the floor, quiet or not (the round trip is
    // measured whenever packets come, whatever the reports in them say).
    ++m_floorHeldTicks;
    return m_tick++;
}


void NetClock::OnMisses( uint32_t InMisses )
{
    if( !m_settings.AdaptiveSlack || InMisses == 0 || InCooldown() )
    {
        return;
    }
    // On top of the target as it is, the floor's part too: a link whose jitter holds the target up
    // and still misses needs more than that.
    m_grown = std::min( m_settings.MaxSlack, m_target + static_cast<float>( InMisses ) );
    m_target = std::max( m_grown, m_floor );
    m_cleanTicks = 0;
}


void NetClock::SetJitter( double InSeconds )
{
    if( !m_settings.AdaptiveSlack )
    {
        return;
    }
    const float jitterTicks = static_cast<float>( std::max( 0.0, InSeconds ) / m_settings.TickSeconds );
    m_jitterFloor = std::min( m_settings.MaxSlack, std::max( m_settings.MinSlack, std::ceil( 2.f * jitterTicks ) ) );
    if( !m_hasJitter )
    {
        // Not a measurement yet (the deviation starts at half the round trip): the link starts that
        // deep and eases down as from the starting target, a quarter tick a second.
        m_hasJitter = true;
        m_grown = std::max( m_grown, m_jitterFloor );
    }
    if( m_jitterFloor >= m_floor )
    {
        m_floor = m_jitterFloor;
        m_floorHeldTicks = 0;
    }
    m_target = std::max( m_grown, m_floor );
}


void NetClock::Start( uint32_t InTick )
{
    m_tick = InTick;
    m_accumulator = 0.0;
    m_dilation = 0.f;
    m_hasResynced = false;
    m_quietTicks = 0;
}


int NetClock::Advance( double InRealSeconds )
{
    m_accumulator += InRealSeconds * GetScale();
    const int ticks = static_cast<int>( std::floor( m_accumulator / m_settings.TickSeconds ) );
    m_accumulator -= ticks * m_settings.TickSeconds;
    return ticks;
}


void NetClock::OnStall()
{
    m_dilation = 0.f;
}


bool NetClock::InCooldown() const
{
    return m_hasResynced && m_tick - m_resyncedAt < m_settings.ResyncCooldownTicks;
}


void NetClock::OnSlackReport( float InSlack, float InArrived, float InBehindTicks )
{
    if( InCooldown() )
    {
        return;
    }
    m_heard = true;
    m_quietTicks = 0;
    float error = InSlack - m_target;
    // Behind: every command arrives after its tick. The smoothed slack and the slack the newest
    // command arrived with must both say so (the smoothed one lags a gap's end); the jump goes by
    // the lesser.
    const float behind = -std::max( InSlack, InArrived );
    if( behind > InBehindTicks )
    {
        error = -behind - m_target;
    }
    if( std::abs( error ) > m_settings.ResyncTicks || behind > InBehindTicks )
    {
        // Too far ahead: step back (the commands for those ticks get sent again); too far behind:
        // skip ahead.
        const int64_t jump = static_cast<int64_t>( std::lround( error ) );
        m_tick = static_cast<uint32_t>( static_cast<int64_t>( m_tick ) - jump );
        m_dilation = 0.f;
        m_hasResynced = true;
        m_resyncedAt = m_tick;
        ++m_resyncs;
        return;
    }
    // Ahead of the target: slow down; behind: speed up.
    m_dilation = std::clamp( -error * m_settings.Gain, -m_settings.MaxDilation, m_settings.MaxDilation );
}
