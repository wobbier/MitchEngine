#pragma once
#include "Math/Bounds.h"
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace Moonlight
{
    // A surface drawn out along a line and thinned across it, more toward one end: what a body
    // falling at a great mass does (StandardMaterial::Stretch; Assets/Shaders/Stretch.sh is this
    // same map in the vertex shader, and has to be kept the same by hand).
    //
    // In world space, with s the distance of a point ahead of Centre along Axis:
    //   lengthening at s      L(s) = 1 + Amount * exp( Gradient * s )
    //   the point goes to     Centre + Axis * ( s + Amount * ( exp( Gradient * s ) - 1 ) / Gradient )
    //   and what lies across the axis is scaled by L(s)^-Thin.
    // Amount 0 is the surface as it is. Past kReach either way the lengthening stops growing.
    //
    // Two more, both on top of that:
    //   Gathered (0..1) closes the surface's own line (the axis) on the straight line to Gather
    //   from where the stretch puts what was GatherFrom ahead of Centre (negative: behind it),
    //   what is across it keeping its width: a point of the line is moved
    //   Gathered * ( 1 - ( 1 - u )^2 ) of the way to the point u of the way along that line, with
    //   u = clamp( ( t - f ) / ( r - f ), 0, 1 ), t being how far ahead of Centre the stretch has
    //   put it, and f and r how far it puts what was GatherFrom and GatherReach ahead. So the
    //   part GatherReach ahead of the centre lands on Gather itself, whatever the stretch (what
    //   is further ahead goes on from there along the axis), what is behind GatherFrom stays, and
    //   surfaces with different centres and the same Gather meet at it. GatherSwirl (turns)
    //   then turns where that leaves the point about the line through Gather along the axis,
    //   by GatherSwirl * Gathered * u of a turn: the way in is a spiral closing on that line,
    //   and surfaces gathered together wind round each other into it. GatherRun draws what is
    //   past the point out along the axis that many times as far: one long line from it.
    //   Split (metres) parts the surface's colours: it is drawn once for each of red, green and
    //   blue (Channels), red Split * ( 1 - 1 / L ) to one side of where the stretch puts it and
    //   blue as far to the other, the side turning round the axis Twist times a metre. The gather
    //   closes the three with the rest.
    struct VertexStretch
    {
        static constexpr float kReach = 8.f;

        glm::vec3 Centre{ 0.f };
        glm::vec3 Axis{ 0.f };      // unit length, or zero: no stretch
        float Amount = 0.f;
        float Gradient = 0.f;       // per metre
        float Thin = 0.5f;
        float Split = 0.f;          // metres; 0: one draw, the colours together
        float Twist = 0.f;          // turns per metre
        float Gathered = 0.f;       // 0..1
        glm::vec3 Gather{ 0.f };
        float GatherReach = 1.f;    // metres ahead of Centre, unstretched
        float GatherFrom = 0.f;     // metres ahead of Centre, unstretched (behind: negative)
        float GatherSwirl = 0.f;    // turns round the line through Gather on the way in
        float GatherRun = 1.f;      // how many times as far what is past Gather runs on from it

        // Toward: the point it is drawn out at. Nothing when that is where the centre is.
        static VertexStretch Make( const glm::vec3& InToward, const glm::vec3& InCentre, float InAmount, float InGradient, float InThin )
        {
            VertexStretch stretch;
            const glm::vec3 way = InToward - InCentre;
            const float length = glm::length( way );
            if( InAmount > 0.f && length > 1e-4f && std::isfinite( length ) )
            {
                stretch.Centre = InCentre;
                stretch.Axis = way / length;
                stretch.Amount = InAmount;
                stretch.Gradient = InGradient;
                stretch.Thin = InThin;
            }
            return stretch;
        }

        bool Active() const
        {
            return Amount > 0.f;
        }

        // How much longer (x) and how much thinner (y) the surface is at InWorld.
        glm::vec2 ScaleAt( const glm::vec3& InWorld ) const
        {
            if( !Active() )
            {
                return glm::vec2( 1.f );
            }
            const float held = std::clamp( glm::dot( InWorld - Centre, Axis ), -kReach, kReach );
            const float longer = 1.f + Amount * std::exp( Gradient * held );
            return glm::vec2( longer, std::pow( longer, -Thin ) );
        }

        glm::vec3 Apply( const glm::vec3& InWorld ) const
        {
            if( !Active() )
            {
                return InWorld;
            }
            const glm::vec3 rel = InWorld - Centre;
            const float s = glm::dot( rel, Axis );
            const glm::vec3 across = rel - Axis * s;
            const float longer = 1.f + Amount * std::exp( Gradient * std::clamp( s, -kReach, kReach ) );
            const float along = Along( s );
            return Centre + Gathering( Axis * along, along ) + across * std::pow( longer, -Thin );
        }

        // How far ahead of the centre the stretch puts what was InS metres ahead of it.
        float Along( float InS ) const
        {
            const float held = std::clamp( InS, -kReach, kReach );
            const float e = std::exp( Gradient * held );
            const float h = std::fabs( Gradient ) > 1e-4f ? ( e - 1.f ) / Gradient + ( InS - held ) * e : InS;
            return InS + Amount * h;
        }

        // How many times the surface is drawn: once, or once for each colour channel when split.
        int Channels() const
        {
            return Active() && Split != 0.f ? 3 : 1;
        }

        // Where the stretch has InPlaced a point of the surface's own line (from the centre),
        // InAlong metres ahead of it, once gathered.
        glm::vec3 Gathering( const glm::vec3& InPlaced, float InAlong ) const
        {
            if( Gathered <= 0.f )
            {
                return InPlaced;
            }
            const float reach = Along( GatherReach );
            const float from = Along( GatherFrom );
            if( reach - from <= 1e-4f )
            {
                return InPlaced;
            }
            const float u = std::clamp( ( InAlong - from ) / ( reach - from ), 0.f, 1.f );
            const glm::vec3 start = Axis * from;
            const glm::vec3 meet = Gather - Centre;
            const glm::vec3 target = start + ( meet - start ) * u + Axis * ( std::max( InAlong - reach, 0.f ) * GatherRun );
            const glm::vec3 closed = glm::mix( InPlaced, target, Gathered * ( 1.f - ( 1.f - u ) * ( 1.f - u ) ) );
            const float wind = 6.2831853f * GatherSwirl * Gathered * u;
            if( wind == 0.f )
            {
                return closed;
            }
            const glm::vec3 off = closed - meet;
            const glm::vec3 back = Axis * glm::dot( off, Axis );
            const glm::vec3 wide = off - back;
            return meet + back + wide * std::cos( wind ) + glm::cross( Axis, wide ) * std::sin( wind );
        }

        // Grows a world-space box to hold what is in it once stretched (its corners, mapped; the
        // box as it was stays inside, so nothing is culled that an unstretched part still shows).
        void Expand( AABB& ioBounds ) const
        {
            if( !Active() || !ioBounds.IsValid() )
            {
                return;
            }
            const AABB box = ioBounds;
            for( int corner = 0; corner < 8; ++corner )
            {
                const glm::vec3 at( ( corner & 1 ) ? box.Max.x : box.Min.x, ( corner & 2 ) ? box.Max.y : box.Min.y, ( corner & 4 ) ? box.Max.z : box.Min.z );
                ioBounds.Encapsulate( Vector3( Apply( at ) ) );
            }
            // What is gathered runs to the point.
            if( Gathered > 0.f )
            {
                ioBounds.Encapsulate( Vector3( Gather ) );
                ioBounds.Encapsulate( Vector3( Centre + Axis * Along( GatherFrom ) ) );
                // Swirled, the way there swings out as far round the line as it started off it.
                if( GatherSwirl != 0.f )
                {
                    const glm::vec3 off = Centre + Axis * Along( GatherFrom ) - Gather;
                    const Vector3 wide( glm::length( off - Axis * glm::dot( off, Axis ) ) );
                    const Vector3 lowest = ioBounds.Min - wide;
                    const Vector3 highest = ioBounds.Max + wide;
                    ioBounds.Encapsulate( lowest );
                    ioBounds.Encapsulate( highest );
                }
            }
            // The colour strands stand off to either side.
            const Vector3 strand( std::fabs( Split ) );
            ioBounds.Encapsulate( ioBounds.Min - strand );
            ioBounds.Encapsulate( ioBounds.Max + strand );
        }

        // The shader's u_stretch[5]: (Centre, Amount), (Axis, Gradient), (Thin, strand, Twist,
        // Gathered), (Gather, depth nudge), (GatherReach, GatherFrom, GatherSwirl, GatherRun). InChannel: which of a split surface's draws this is
        // (0 red, 1 green, 2 blue), or -1 for the surface drawn once. Each later draw is nudged
        // nearer the eye in depth, by more than the strands stand apart, so it lies on the one
        // before where they overlap.
        void Pack( float ( &OutUniform )[20], int InChannel = -1 ) const
        {
            const bool split = InChannel >= 0 && Channels() > 1;
            const float strand = split ? Split * static_cast<float>( InChannel - 1 ) : 0.f;
            const float nudge = split ? static_cast<float>( InChannel ) * ( 2.f * std::fabs( Split ) + 0.01f ) : 0.f;
            const float packed[20] = { Centre.x, Centre.y, Centre.z, Amount, Axis.x, Axis.y, Axis.z, Gradient, Thin, strand, Twist, Gathered, Gather.x, Gather.y, Gather.z, nudge, GatherReach, GatherFrom, GatherSwirl, GatherRun };
            std::copy( packed, packed + 20, OutUniform );
        }
    };
}
