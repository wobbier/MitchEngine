#include "Graphics/RenderTextureOcclusion.h"
#include <algorithm>
#include <cmath>

namespace Moonlight
{
    RenderTextureOcclusion& RenderTextureOcclusion::Get()
    {
        static RenderTextureOcclusion s_instance;
        return s_instance;
    }


    void RenderTextureOcclusion::BeginFrame( uint32_t InFrame )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        for( FrameRecord& record : m_frames )
        {
            record.Over = true;
        }
        m_frame = InFrame;
        m_started = true;
        m_hasUpcoming = false;
        // Answers that never came count as seen.
        for( size_t i = 0; i < m_tickets.size(); )
        {
            if( InFrame - m_tickets[i].Frame > kMaxPendingFrames )
            {
                const Ticket expired = m_tickets[i];
                m_tickets.erase( m_tickets.begin() + static_cast<std::ptrdiff_t>( i ) );
                ResolveLocked( expired, true );
                continue;
            }
            ++i;
        }
        FrameRecord record;
        record.Frame = InFrame;
        m_frames.push_back( std::move( record ) );
        Settle();
    }


    void RenderTextureOcclusion::AddViewer( const Viewer& InViewer )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if( FrameRecord* record = m_started ? FindFrame( m_frame ) : nullptr )
        {
            record->Viewers.push_back( InViewer );
        }
    }


    void RenderTextureOcclusion::SetUpcomingViewer( const Viewer* InViewer )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_hasUpcoming = InViewer != nullptr;
        if( InViewer )
        {
            m_upcoming = *InViewer;
        }
    }


    uint32_t RenderTextureOcclusion::Open( const uint16_t* InTextures, uint32_t InCount )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        FrameRecord* record = m_started ? FindFrame( m_frame ) : nullptr;
        if( !record || !InTextures || InCount == 0 || InCount > kMaxTexturesPerQuery || record->Queries >= kMaxQueriesPerFrame || m_tickets.size() >= kMaxPendingQueries )
        {
            return 0;
        }
        ++record->Queries;
        Ticket ticket;
        ticket.Id = m_nextTicket++;
        if( m_nextTicket == 0 )
        {
            m_nextTicket = 1;
        }
        ticket.Frame = m_frame;
        for( uint32_t i = 0; i < InCount; ++i )
        {
            ticket.Textures[ticket.Count++] = InTextures[i];
            auto it = std::find_if( record->Textures.begin(), record->Textures.end(), [&]( const TextureState& InState ) { return InState.Texture == InTextures[i]; } );
            if( it == record->Textures.end() )
            {
                record->Textures.push_back( { InTextures[i], 0, false } );
                it = record->Textures.end() - 1;
            }
            ++it->Pending;
        }
        m_tickets.push_back( ticket );
        return ticket.Id;
    }


    void RenderTextureOcclusion::Resolve( uint32_t InTicket, bool InVisible )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        auto it = std::find_if( m_tickets.begin(), m_tickets.end(), [InTicket]( const Ticket& InEntry ) { return InEntry.Id == InTicket; } );
        if( it == m_tickets.end() )
        {
            return;
        }
        const Ticket ticket = *it;
        m_tickets.erase( it );
        ResolveLocked( ticket, InVisible );
        Settle();
    }


    bool RenderTextureOcclusion::IsHidden( uint16_t InTexture ) const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        const auto it = m_verdicts.find( InTexture );
        if( it == m_verdicts.end() || !it->second.Hidden || m_frame - it->second.Frame > kMaxVerdictAge )
        {
            return false;
        }
        // The cameras now: the newest frame's (the one rendered last, when asked between frames).
        const FrameRecord* now = nullptr;
        for( const FrameRecord& record : m_frames )
        {
            if( record.Frame == m_frame )
            {
                now = &record;
            }
            // A later draw of it still waiting long after its answer was due: the GPU is running
            // behind, and the screen may have come out from behind its cover meanwhile.
            if( static_cast<int32_t>( record.Frame - it->second.Frame ) > 0 && m_frame - record.Frame > kMaxAnswerFrames )
            {
                for( const TextureState& state : record.Textures )
                {
                    if( state.Texture == InTexture && state.Pending > 0 )
                    {
                        return false;
                    }
                }
            }
        }
        if( !now || !SameViewers( it->second.Viewers, now->Viewers ) )
        {
            return false;
        }
        if( m_hasUpcoming )
        {
            const auto& viewers = it->second.Viewers;
            if( std::none_of( viewers.begin(), viewers.end(), [this]( const Viewer& InViewer ) { return SameViewer( InViewer, m_upcoming ); } ) )
            {
                return false;
            }
        }
        return true;
    }


    void RenderTextureOcclusion::Reset()
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_frames.clear();
        m_tickets.clear();
        m_verdicts.clear();
        m_started = false;
        m_hasUpcoming = false;
        m_frame = 0;
    }


    void RenderTextureOcclusion::Forget( uint16_t InTexture )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_verdicts.erase( InTexture );
    }


    uint32_t RenderTextureOcclusion::GetPendingCount() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        return static_cast<uint32_t>( m_tickets.size() );
    }


    uint32_t RenderTextureOcclusion::GetFrame() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        return m_frame;
    }


    RenderTextureOcclusion::FrameRecord* RenderTextureOcclusion::FindFrame( uint32_t InFrame )
    {
        for( FrameRecord& record : m_frames )
        {
            if( record.Frame == InFrame )
            {
                return &record;
            }
        }
        return nullptr;
    }


    void RenderTextureOcclusion::ResolveLocked( const Ticket& InTicket, bool InVisible )
    {
        FrameRecord* record = FindFrame( InTicket.Frame );
        if( !record )
        {
            return;
        }
        for( uint8_t i = 0; i < InTicket.Count; ++i )
        {
            for( TextureState& state : record->Textures )
            {
                if( state.Texture == InTicket.Textures[i] && state.Pending > 0 )
                {
                    --state.Pending;
                    state.Visible = state.Visible || InVisible;
                }
            }
        }
    }


    void RenderTextureOcclusion::Settle()
    {
        for( FrameRecord& record : m_frames )
        {
            if( !record.Over )
            {
                continue;
            }
            for( size_t i = 0; i < record.Textures.size(); )
            {
                const TextureState& state = record.Textures[i];
                if( state.Pending > 0 )
                {
                    ++i;
                    continue;
                }
                // Frames settle out of order when an older one waits longer: only a newer verdict
                // replaces the one standing.
                Verdict& verdict = m_verdicts[state.Texture];
                if( verdict.Frame == 0 || static_cast<int32_t>( record.Frame - verdict.Frame ) >= 0 )
                {
                    verdict.Frame = record.Frame;
                    verdict.Hidden = !state.Visible;
                    verdict.Viewers = record.Viewers;
                }
                record.Textures.erase( record.Textures.begin() + static_cast<std::ptrdiff_t>( i ) );
            }
        }
        // Keep the newest frame (its cameras are "now") and every frame still waiting on the GPU.
        m_frames.erase( std::remove_if( m_frames.begin(), m_frames.end(), [this]( const FrameRecord& InRecord ) {
            return InRecord.Over && InRecord.Textures.empty() && InRecord.Frame != m_frame;
        } ), m_frames.end() );
        // Verdicts nobody can use any more.
        for( auto it = m_verdicts.begin(); it != m_verdicts.end(); )
        {
            if( m_frame - it->second.Frame > kMaxVerdictAge + kMaxPendingFrames )
            {
                it = m_verdicts.erase( it );
            }
            else
            {
                ++it;
            }
        }
    }


    bool RenderTextureOcclusion::SameViewer( const Viewer& InA, const Viewer& InB )
    {
        if( InA.Orthographic != InB.Orthographic )
        {
            return false;
        }
        const float dx = InA.Position[0] - InB.Position[0];
        const float dy = InA.Position[1] - InB.Position[1];
        const float dz = InA.Position[2] - InB.Position[2];
        if( dx * dx + dy * dy + dz * dz > kViewerMove * kViewerMove )
        {
            return false;
        }
        const float lengths = std::sqrt( ( InA.Front[0] * InA.Front[0] + InA.Front[1] * InA.Front[1] + InA.Front[2] * InA.Front[2] ) * ( InB.Front[0] * InB.Front[0] + InB.Front[1] * InB.Front[1] + InB.Front[2] * InB.Front[2] ) );
        const float dot = InA.Front[0] * InB.Front[0] + InA.Front[1] * InB.Front[1] + InA.Front[2] * InB.Front[2];
        if( !( lengths > 0.f ) || dot < kViewerTurnCos * lengths )
        {
            return false;
        }
        return std::fabs( InA.Scale - InB.Scale ) <= kViewerZoom * std::max( std::fabs( InA.Scale ), std::fabs( InB.Scale ) );
    }


    bool RenderTextureOcclusion::SameViewers( const std::vector<Viewer>& InA, const std::vector<Viewer>& InB )
    {
        // The same number of cameras, each near one of the others (in any order).
        if( InA.empty() || InA.size() != InB.size() )
        {
            return false;
        }
        for( const Viewer& a : InA )
        {
            if( std::none_of( InB.begin(), InB.end(), [&a]( const Viewer& InViewer ) { return SameViewer( a, InViewer ); } ) )
            {
                return false;
            }
        }
        return true;
    }
}
