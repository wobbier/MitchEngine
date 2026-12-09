#pragma once
#include <doctest/doctest.h>
#include "Graphics/ShaderCompiler.h"
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// Shader tests that run shaderc (a child process) skip visibly in a build without processes
// (ME_PROCESSES off: the Lean flavor):  if( ShaderTestSupport::SkipWithoutShaderc() ) return;
namespace ShaderTestSupport
{
    inline bool SkipWithoutShaderc()
    {
        if( Moonlight::ShaderCompiler::IsAvailable() )
        {
            return false;
        }
        MESSAGE( "skipped: this build starts no child processes (ME_PROCESSES off), so it can't run shaderc" );
        return true;
    }


    // ME-463: the uniform table of a compiled bgfx shader binary (shaderc's format version 13:
    // magic, two hashes, the raw srv/uav masks, then the uniforms). For GLSL and GLSL ES binaries
    // RegCount is the uniform's vec4 slots (a mat4 is 4, an array is num times that).
    struct ShaderBinaryUniform
    {
        std::string Name;
        bool IsSampler = false;
        uint8_t Num = 0;
        uint16_t RegCount = 0;
    };

    struct ShaderBinaryInfo
    {
        bool Valid = false;
        char Stage = 0;     // 'V', 'F' or 'C'
        std::vector<ShaderBinaryUniform> Uniforms;

        int CountSamplers() const
        {
            int count = 0;
            for( const ShaderBinaryUniform& uniform : Uniforms )
            {
                count += uniform.IsSampler ? 1 : 0;
            }
            return count;
        }

        // vec4 slots of the non-sampler uniforms; InSkipName's are left out (0 = count them all).
        int CountUniformVectors( const char* InSkipName = nullptr ) const
        {
            int count = 0;
            for( const ShaderBinaryUniform& uniform : Uniforms )
            {
                if( !uniform.IsSampler && !( InSkipName && uniform.Name == InSkipName ) )
                {
                    count += uniform.RegCount;
                }
            }
            return count;
        }

        const ShaderBinaryUniform* Find( const std::string& InName ) const
        {
            for( const ShaderBinaryUniform& uniform : Uniforms )
            {
                if( uniform.Name == InName )
                {
                    return &uniform;
                }
            }
            return nullptr;
        }
    };

    inline ShaderBinaryInfo ReadShaderBinary( const std::string& InPath )
    {
        ShaderBinaryInfo info;
        std::ifstream file( InPath, std::ios::binary );
        const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
        size_t at = 0;
        const auto read = [&]( void* OutValue, size_t InSize ) {
            if( at + InSize > bytes.size() )
            {
                return false;
            }
            std::memcpy( OutValue, bytes.data() + at, InSize );
            at += InSize;
            return true;
        };
        uint8_t magic[4] = {};
        uint32_t skipped[4] = {};   // input hash, output hash, srv mask, uav mask
        uint16_t count = 0;
        if( !read( magic, 4 ) || magic[3] != 13 || ( magic[0] != 'V' && magic[0] != 'F' && magic[0] != 'C' ) || magic[1] != 'S' || magic[2] != 'H'
            || !read( skipped, sizeof( skipped ) ) || !read( &count, sizeof( count ) ) )
        {
            return info;
        }
        constexpr uint8_t kSamplerBit = 0x20;   // bgfx's kUniformSamplerBit
        for( uint16_t i = 0; i < count; ++i )
        {
            uint8_t nameSize = 0;
            if( !read( &nameSize, 1 ) || at + nameSize > bytes.size() )
            {
                return info;
            }
            ShaderBinaryUniform uniform;
            uniform.Name.assign( reinterpret_cast<const char*>( bytes.data() + at ), nameSize );
            at += nameSize;
            uint8_t type = 0;
            uint16_t regIndex = 0;
            uint8_t texComponent = 0;
            uint8_t texDimension = 0;
            uint16_t texFormat = 0;
            if( !read( &type, 1 ) || !read( &uniform.Num, 1 ) || !read( &regIndex, 2 ) || !read( &uniform.RegCount, 2 )
                || !read( &texComponent, 1 ) || !read( &texDimension, 1 ) || !read( &texFormat, 2 ) )
            {
                return info;
            }
            uniform.IsSampler = ( type & kSamplerBit ) != 0;
            info.Uniforms.push_back( uniform );
        }
        info.Stage = static_cast<char>( magic[0] );
        info.Valid = true;
        return info;
    }
}
