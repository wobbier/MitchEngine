#pragma once
#include "Math/Vector3.h"
#include <Math/Vector2.h>
#include <utility>

namespace Mathf
{
    inline float Clamp( float Min, float Max, float Val )
    {
        if( Val < Min )
        {
            return Min;
        }
        if( Val > Max )
        {
            return Max;
        }
        return Val;
    }

    inline float Abs( float input )
    {
        if( input < 0.f )
        {
            input *= -1.f;
        }
        return input;
    }

    inline float Lerp( float v0, float v1, float t )
    {
        return ( 1.f - t ) * v0 + t * v1;
    }

    inline Vector3 Lerp( const Vector3& start, const Vector3& end, float percent )
    {
        return ( start + ( end - start ) * percent );
    }

    inline float Round( float number )
    {
        return std::round( number );
    }

    inline constexpr float Radians( float number )
    {
        return glm::radians( number );
    }

    inline float Degrees( float rads )
    {
        return glm::degrees( rads );
    }

    // Euler degrees that aim local +Z along direction with zero roll.
    inline Vector3 LookEulerDegrees( const Vector3& direction )
    {
        const float horizontal = std::hypot( direction.x, direction.z );
        return Vector3( Degrees( std::atan2( -direction.y, horizontal ) ), Degrees( std::atan2( direction.x, direction.z ) ), 0.f );
    }

    template<class T>
    inline auto Sign( T inSign )
    {
        if( inSign > 0 ) return 1;
        if( inSign < 0 ) return -1;
        return 0;
    }

    inline Vector2 KeepAspect( const Vector2& inSize, const Vector2& inSizeConstraints )
    {
        const float bestRatio = std::min( inSizeConstraints.x / inSize.x, inSizeConstraints.y / inSize.y );
        return { inSize.x * bestRatio, inSize.y * bestRatio };
    }

    inline float Min( float x, float y )
    {
        return std::min( x, y );
    }

    inline float Max( float x, float y )
    {
        return std::max( x, y );
    }
}
