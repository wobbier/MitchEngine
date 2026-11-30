#pragma once
#include "Dementia.h"

#if USING( ME_RMLUI )

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/FontEngineInterface.h>
#include <RmlUi/Core/RenderManager.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Builds the glyph textures a context's text will need now, not when each piece of text first shows.
//
// RmlUi makes a font's textures the first time something drawn uses them: one set for each font
// size and font-effect (outline, shadow, glow, blur). An effect's set is filtered glyph by glyph on
// the calling thread, a few milliseconds for one size of text. So text that only shows later (a
// score popup, a subtitle, anything under a data-if) costs a frame the moment it does, and so does
// the first character outside the ones a size has drawn so far: it rebuilds every set of that size.
//
// Warm walks every document in the context, shown or hidden, and for each text node asks the font
// engine for its font and effects exactly as the node will, then loads the textures. InCharacters
// adds characters the documents will show later that aren't in them now (lyrics, names, a
// translated string table): ASCII is always there, RmlUi loads it with every face.
//
// Call it after a Context::Update that followed the documents' load, so their styles are resolved.
namespace RmlTextWarmup
{
    struct Result
    {
        // Font size and effect combinations found, and textures looked at across them (a texture
        // that was already made is counted too).
        int Styles = 0;
        int Textures = 0;
    };

    inline Result Warm( Rml::Context& InContext, std::string_view InCharacters = {} )
    {
        Result result;
        Rml::FontEngineInterface* fonts = Rml::GetFontEngineInterface();
        if( fonts == nullptr )
        {
            return result;
        }

        // What each text node will ask the font engine for (ElementText::UpdateFontEffects).
        std::vector<std::pair<Rml::FontFaceHandle, Rml::FontEffectsHandle>> styles;
        std::vector<Rml::Element*> stack;
        for( int i = 0; i < InContext.GetNumDocuments(); ++i )
        {
            if( Rml::ElementDocument* document = InContext.GetDocument( i ) )
            {
                stack.push_back( document );
            }
        }
        while( !stack.empty() )
        {
            Rml::Element* element = stack.back();
            stack.pop_back();
            for( int i = 0; i < element->GetNumChildren( true ); ++i )
            {
                stack.push_back( element->GetChild( i ) );
            }
            if( rmlui_dynamic_cast<Rml::ElementText*>( element ) == nullptr )
            {
                continue;
            }
            const Rml::FontFaceHandle face = element->GetFontFaceHandle();
            if( face == 0 )
            {
                continue;
            }
            static const Rml::FontEffectList kNoEffects;
            const Rml::FontEffectList* effects = &kNoEffects;
            Rml::FontEffectsPtr held;
            if( element->GetComputedValues().has_font_effect() )
            {
                if( const Rml::Property* property = element->GetProperty( Rml::PropertyId::FontEffect ) )
                {
                    held = property->Get<Rml::FontEffectsPtr>();
                    if( held )
                    {
                        effects = &held->list;
                    }
                }
            }
            const std::pair<Rml::FontFaceHandle, Rml::FontEffectsHandle> style{ face, fonts->PrepareFontEffects( face, *effects ) };
            bool known = false;
            for( const auto& seen : styles )
            {
                known = known || seen == style;
            }
            if( !known )
            {
                styles.push_back( style );
            }
        }

        Rml::RenderManager& renderManager = InContext.GetRenderManager();
        const Rml::String characters( InCharacters );
        static const Rml::String kLanguage;
        const Rml::TextShapingContext shaping{ kLanguage };
        // The new characters go into every face first: one that arrives after a face's textures
        // were made would only rebuild them.
        if( !characters.empty() )
        {
            for( const auto& style : styles )
            {
                Rml::TexturedMeshList meshes;
                fonts->GenerateString( renderManager, style.first, style.second, characters, Rml::Vector2f( 0.f, 0.f ), Rml::ColourbPremultiplied( 255, 255 ), 1.f, shaping, meshes );
            }
        }
        for( const auto& style : styles )
        {
            Rml::TexturedMeshList meshes;
            fonts->GenerateString( renderManager, style.first, style.second, characters, Rml::Vector2f( 0.f, 0.f ), Rml::ColourbPremultiplied( 255, 255 ), 1.f, shaping, meshes );
            for( const Rml::TexturedMesh& mesh : meshes )
            {
                // Asking a generated texture for its size is what makes it.
                if( mesh.texture )
                {
                    mesh.texture.GetDimensions();
                    ++result.Textures;
                }
            }
        }
        result.Styles = static_cast<int>( styles.size() );
        return result;
    }
}

#endif
