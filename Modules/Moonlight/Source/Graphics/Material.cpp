#include "Material.h"
#include "optick.h"
#include "Texture.h"
#include "Resource/ResourceCache.h"
#include "bgfx/defines.h"
#include "Utils/HavanaUtils.h"
#include "ImGuiTheme.h"
#include "Utils/ImGuiUtils.h"
#include "Events/EditorEvents.h"
#include "Types/AssetDescriptor.h"

namespace Moonlight
{
    std::atomic<uint64_t> MaterialRevision::s_changes{ 0 };
    std::atomic<uint64_t> MaterialRevision::s_external{ 0 };


    Material::Material( const std::string& MaterialTypeName, const std::string& ShaderPath )
        : Resource( Path( ShaderPath ) )
        , DiffuseColor( 1.f, 1.f, 1.f )
        , Tiling( 1.f, 1.f )
        , Offset( 0.f, 0.f )
        , Textures( TextureType::Count, nullptr )
        , TypeName( MaterialTypeName )
    {
        LoadShader( ShaderPath );
    }

    Material::Material( const Path& InFilePath, WrapMode mode /*= WrapMode::Wrap */ )
        : Resource( InFilePath )
    {

    }

    Material::~Material()
    {
    }

    void Material::LoadShader( const std::string& inShaderName )
    {
        MarkChanged();
        ShaderName = inShaderName;
        if( inShaderName.length() > 0 )
        {
            // Materials come and go with scenes, spawns and model loads: never block on a shader
            // (meshes draw once it's ready; the engine's own shaders are loaded at startup).
            Writable( MeshShader ) = ShaderCommand( inShaderName, ShaderLoad::Async );
        }
    }

    const bool Material::IsTransparent() const
    {
        if( RenderMode == RenderingMode::Transparent )
        {
            return true;
        }
        else if( Textures[TextureType::Opacity] && GetAlphaCutoff() <= 0.f )
        {
            return true;
        }
        return false;
    }

    void Material::SetRenderMode( RenderingMode newMode )
    {
        SetDrawValue( RenderMode, newMode );
    }


    void Material::SetDiffuseColor( const Vector3& InColor )
    {
        SetDrawValue( DiffuseColor, InColor );
    }


    void Material::SetTiling( const Vector2& InTiling )
    {
        SetDrawValue( Tiling, InTiling );
    }


    void Material::SetOffset( const Vector2& InOffset )
    {
        SetDrawValue( Offset, InOffset );
    }


    void Material::SetFaceMode( RenderFaceMode InMode )
    {
        SetDrawValue( FaceMode, InMode );
    }


    void Material::SetBlendMode( BlendMode InMode )
    {
        SetDrawValue( AlphaBlendMode, InMode );
    }


    void Material::SetSupportsInstancing( bool InSupports )
    {
        SetDrawValue( SupportsInstancing, InSupports );
    }


    uint64_t Material::GetDrawStateHash()
    {
        auto mix = []( uint64_t h, uint64_t v ) {
            return h ^ ( v + 0x9e3779b97f4a7c15ULL + ( h << 6 ) + ( h >> 2 ) );
        };
        float cutoff = GetAlphaCutoff();
        uint32_t cutoffBits = 0u;
        std::memcpy( &cutoffBits, &cutoff, sizeof( cutoffBits ) );
        uint64_t h = GetInstanceBatchKey();
        h = mix( h, IsTransparent() );
        h = mix( h, SupportsInstancing );
        h = mix( h, cutoffBits );
        h = mix( h, CastsShadows() );
        h = mix( h, bgfx::isValid( GetShadowProgram( false ) ) );
        h = mix( h, MeshShader.IsLoaded() );
        return h;
    }

    void Material::OnSerialize( json& OutJson )
    {
        OutJson["Type"] = TypeName;
        OutJson["FaceMode"] = FaceMode;
        OutJson["BlendMode"] = AlphaBlendMode;
        OutJson["RenderMode"] = RenderMode;
        OutJson["DiffuseColor"] = { DiffuseColor.x, DiffuseColor.y, DiffuseColor.z };
        OutJson["Tiling"] = { Tiling.x, Tiling.y };
        if( Offset.x != 0.f || Offset.y != 0.f )
        {
            OutJson["Offset"] = { Offset.x, Offset.y };
        }
        for( unsigned int type = 0; type < TextureType::Count; ++type )
        {
            // A covered slot saves the texture it covers (CoverTexture).
            auto texture = ( m_coveredMask & ( 1u << type ) ) != 0 ? m_coveredTextures[type] : Textures[type];
            if( texture )
            {
                json& savedTexture = OutJson["Textures"][Texture::ToString( static_cast<TextureType>( type ) )];
                savedTexture["Path"] = texture->GetPath().GetLocalPath();
                savedTexture["RenderMode"] = GetRenderingModeString( RenderMode );
            }
        }
    }

    void Material::OnDeserialize( const json& InJson )
    {
        if( InJson.contains( "Type" ) )
        {
            TypeName = InJson["Type"];
        }
        if( InJson.contains( "DiffuseColor" ) )
        {
            SetDiffuseColor( Vector3( (float)InJson["DiffuseColor"][0], (float)InJson["DiffuseColor"][1], (float)InJson["DiffuseColor"][2] ) );
        }
        if( InJson.contains( "Tiling" ) )
        {
            SetTiling( Vector2( (float)InJson["Tiling"][0], (float)InJson["Tiling"][1] ) );
        }
        // Saved only when set: a missing key is no offset (undo and pasting values rely on that).
        Vector2 offset( 0.f, 0.f );
        if( InJson.contains( "Offset" ) && InJson["Offset"].is_array() && InJson["Offset"].size() >= 2 )
        {
            offset = Vector2( (float)InJson["Offset"][0], (float)InJson["Offset"][1] );
        }
        SetOffset( offset );
        if( InJson.contains( "FaceMode" ) )
        {
            SetFaceMode( (RenderFaceMode)InJson["FaceMode"] );
        }
        if( InJson.contains( "BlendMode" ) )
        {
            SetBlendMode( (BlendMode)InJson["BlendMode"] );
        }
        if( InJson.contains( "RenderMode" ) )
        {
            SetRenderMode( (RenderingMode)InJson["RenderMode"] );
        }
        if( InJson.contains( "Textures" ) )
        {
            for( unsigned int type = 0; type < TextureType::Count; ++type )
            {
                if( InJson["Textures"].contains( Texture::ToString( static_cast<TextureType>( type ) ) ) )
                {
                    Path texturePath = Path( InJson["Textures"][Texture::ToString( static_cast<TextureType>( type ) )]["Path"] );
                    SetTexture( static_cast<TextureType>( type ), ResourceCache::GetInstance().GetAsync<Moonlight::Texture>( texturePath ) );
                }
            }
        }
        MarkChanged();
    }

    void Material::CopyValues( Material* mat )
    {
        SetDiffuseColor( mat->DiffuseColor );
        Textures = mat->Textures;
        SetRenderMode( mat->RenderMode );
        SetTiling( mat->Tiling );
        SetOffset( mat->Offset );
        SetDrawValue( MeshShader, mat->MeshShader );
        SetBlendMode( mat->AlphaBlendMode );
        MarkChanged();
    }

#if USING( ME_TOOLS )
    void Material::AssignTexture( TextureType InType, const Path& InPath )
    {
        if( InType == TextureType::Normal )
        {
            TextureResourceMetadata::MarkAsNormalMap( InPath );
        }
        SetTexture( InType, ResourceCache::GetInstance().Get<Moonlight::Texture>( InPath ) );
    }
#endif


    void Material::SetTexture( const TextureType& textureType, std::shared_ptr<Moonlight::Texture> loadedTexture )
    {
        if( Textures[textureType] != loadedTexture )
        {
            Textures[textureType] = std::move( loadedTexture );
            MarkChanged();
        }
    }


    void Material::CoverTexture( TextureType InType, std::shared_ptr<Moonlight::Texture> InTexture )
    {
        if( InType < 0 || InType >= TextureType::Count )
        {
            return;
        }
        if( m_coveredTextures.empty() )
        {
            m_coveredTextures.assign( TextureType::Count, nullptr );
        }
        if( !IsTextureCovered( InType ) )
        {
            m_coveredTextures[InType] = Textures[InType];
            m_coveredMask |= 1u << InType;
        }
        SetTexture( InType, std::move( InTexture ) );
    }


    void Material::UncoverTexture( TextureType InType )
    {
        if( !IsTextureCovered( InType ) )
        {
            return;
        }
        m_coveredMask &= ~( 1u << InType );
        SetTexture( InType, std::move( m_coveredTextures[InType] ) );
        m_coveredTextures[InType] = nullptr;
    }


    bool Material::IsTextureCovered( TextureType InType ) const
    {
        return InType >= 0 && InType < TextureType::Count && ( m_coveredMask & ( 1u << InType ) ) != 0;
    }


    void Material::ClearTextures()
    {
        Textures.assign( TextureType::Count, nullptr );
        MarkChanged();
    }

    const Moonlight::Texture* Material::GetTexture( const TextureType& type ) const
    {
        if( Textures[type] )
        {
            return Textures[type].get();
        }
        return nullptr;
    }

    const std::vector<std::shared_ptr<Moonlight::Texture>>& Material::GetTextures() const
    {
        return Textures;
    }

    const std::string& Material::GetTypeName() const
    {
        return TypeName;
    }

    uint64_t Material::GetRenderState( uint64_t state ) const
    {
        uint64_t modifiedState = state;
        // this all should be applied when changed and not polled

        if( IsTransparent() )
        {
            switch( AlphaBlendMode )
            {
            case Moonlight::BlendMode::Alpha:
                modifiedState = modifiedState | BGFX_STATE_BLEND_ALPHA;
                break;
            case Moonlight::BlendMode::Premultiply:
                modifiedState = modifiedState | BGFX_STATE_BLEND_FUNC( BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA );
                break;
            case Moonlight::BlendMode::Additive:
                modifiedState = modifiedState | BGFX_STATE_BLEND_ADD;
                break;
            case Moonlight::BlendMode::Multiply:
                modifiedState = modifiedState | BGFX_STATE_BLEND_MULTIPLY;
                break;
            case Moonlight::BlendMode::Count:
            default:
                modifiedState = modifiedState | BGFX_STATE_BLEND_ALPHA;
                break;
            }
        }

        switch( FaceMode )
        {
        case Moonlight::RenderFaceMode::Front:
            modifiedState = modifiedState | BGFX_STATE_CULL_CCW;
            break;
        case Moonlight::RenderFaceMode::Back:
            modifiedState = modifiedState | BGFX_STATE_CULL_CW;
            break;
        case Moonlight::RenderFaceMode::Both:
            // none?
            break;
        case Moonlight::RenderFaceMode::Count:
        default:
            break;
        }

        return modifiedState;
    }

#if USING( ME_TOOLS )
    void Material::OnEditorInspect()
    {
        bool transparent = IsTransparent();
        //if (ImGui::TreeNodeEx("Material", ImGuiTreeNodeFlags_DefaultOpen))
            HavanaUtils::Label( "Render Transparent" );
            ImGui::Checkbox( "##Render Transparent", &transparent );
            if( transparent )
            {
                SetRenderMode( Moonlight::RenderingMode::Transparent );

                HavanaUtils::Label( "Blend Type" );
                if( ImGui::BeginCombo( "##Blend Type", GetBlendModeString( AlphaBlendMode ).c_str() ) )
                {
                    for( unsigned int blendMode = (unsigned int)Moonlight::BlendMode::Alpha; blendMode < (unsigned int)Moonlight::BlendMode::Count; ++blendMode )
                    {
                        if( ImGui::Selectable( GetBlendModeString( (Moonlight::BlendMode)blendMode ).c_str(), ( blendMode == (unsigned int)AlphaBlendMode ) ) )
                        {
                            SetBlendMode( (Moonlight::BlendMode)blendMode );
                        }
                    }
                    ImGui::EndCombo();
                }

            }
            else
            {
                SetRenderMode( Moonlight::RenderingMode::Opaque );
            }

        HavanaUtils::Label( "Face Type" );
        if( ImGui::BeginCombo( "##Face Type", GetRenderFaceModeString( FaceMode ).c_str() ) )
        {
            for( unsigned int faceMode = (unsigned int)Moonlight::RenderFaceMode::Front; faceMode < (unsigned int)Moonlight::RenderFaceMode::Count; ++faceMode )
            {
                if( ImGui::Selectable( GetRenderFaceModeString( (Moonlight::RenderFaceMode)faceMode ).c_str(), ( faceMode == (unsigned int)FaceMode ) ) )
                {
                    SetFaceMode( (Moonlight::RenderFaceMode)faceMode );
                }
            }
            ImGui::EndCombo();
        }

        Vector2 tiling = Tiling;
        Vector2 offset = Offset;
        HavanaUtils::EditableVector( "Tiling", tiling );
        HavanaUtils::EditableVector( "Offset", offset );
        SetTiling( tiling );
        SetOffset( offset );

        //static std::vector<Path> Textures;
        //Path path = Path("Assets");
        //Path engineAssetPath = Path("Engine/Assets");
        //if (Textures.empty())
        //{
        //	Textures.push_back(Path(""));
        //	for (const auto& entry : std::filesystem::recursive_directory_iterator(path.FullPath))
        //	{
        //		Path filePath(entry.path().string());
        //		if ((filePath.LocalPath.rfind(".png") != std::string::npos || filePath.LocalPath.rfind(".jpg") != std::string::npos || filePath.LocalPath.rfind(".tif") != std::string::npos)
        //			&& filePath.LocalPath.rfind(".meta") == std::string::npos
        //			&& filePath.LocalPath.rfind(".dds") == std::string::npos)
        //		{
        //			Textures.push_back(filePath);
        //		}
        //	}

        //	for (const auto& entry : std::filesystem::recursive_directory_iterator(engineAssetPath.FullPath))
        //	{
        //		Path filePath(entry.path().string());
        //		if ((filePath.LocalPath.rfind(".png") != std::string::npos || filePath.LocalPath.rfind(".jpg") != std::string::npos || filePath.LocalPath.rfind(".tif") != std::string::npos)
        //			&& filePath.LocalPath.rfind(".meta") == std::string::npos
        //			&& filePath.LocalPath.rfind(".dds") == std::string::npos)
        //		{
        //			Textures.push_back(filePath);
        //		}
        //	}
        //}
        Vector3 diffuse = DiffuseColor;
        HavanaUtils::ColorButton( "Diffuse Color", diffuse );
        SetDiffuseColor( diffuse );

        {
            int i = 0;
            for( auto texture : GetTextures() )
            {
                float widgetWidth = HavanaUtils::Label( Moonlight::Texture::ToString( static_cast<Moonlight::TextureType>( i ) ) );
                std::string label( "##Texture" + std::to_string( i ) );
                // A field-height thumbnail, the path, then a clear button: one row like any field.
                const bool hasThumbnail = texture && bgfx::isValid( texture->TexHandle );
                if( hasThumbnail )
                {
                    if( ImGui::ImageButton( texture->TexHandle, ImGuiTheme::IconButtonSize(), ImVec2( 0.f, 0.f ), ImVec2( 1.f, 1.f ), 0 ) )
                    {
                        PreviewResourceEvent evt;
                        evt.Subject = texture;
                        evt.Fire();
                    }
                    static bool ViewTexture = true;
                    if( ImGui::BeginPopupModal( "ViewTexture", &ViewTexture, ImGuiWindowFlags_MenuBar ) )
                    {
                        if( ImGui::Button( "Close" ) )
                        {
                            ViewTexture = false;
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::SameLine( 0.f, ImGuiTheme::InnerGap() );
                }

                const int iconButtons = ( hasThumbnail ? 1 : 0 ) + ( texture ? 1 : 0 );
                const ImVec2 selectorSize( std::max( widgetWidth - ImGuiTheme::IconButtonsWidth( iconButtons ), 1.f ), 0.f );
                ImGui::PushID( i );
                if( ImGui::Button( ( ( texture ) ? texture->GetPath().GetLocalPath().data() : "Select Asset" ), selectorSize ) )
                {
                    RequestAssetSelectionEvent evt( [this, i]( Path selectedAsset )
                        {
                            AssignTexture( static_cast<Moonlight::TextureType>( i ), selectedAsset );
                        }, AssetType::Texture );
                    evt.Fire();
                }

                if( ImGui::BeginDragDropTarget() )
                {
                    if( ImGui::AcceptDragDropPayload( AssetDescriptor::kDragAndDropPayload ) )
                    {
                        AssetDescriptor* _p = AssetDescriptor::GetDragged();
                        if( !_p ) return;
                        AssetDescriptor& payload_n = *_p;

                        if( payload_n.Type == AssetType::Texture || payload_n.Type == AssetType::RenderTexture )
                        {
                            AssignTexture( static_cast<Moonlight::TextureType>( i ), Path( payload_n.FullPath ) );
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if( texture )
                {
                    ImGui::SameLine( 0.f, ImGuiTheme::InnerGap() );
                    if( ImGui::Button( "x", ImGuiTheme::IconButtonSize() ) )
                    {
                        SetTexture( static_cast<Moonlight::TextureType>( i ), nullptr );
                    }
                }
                ImGui::PopID();
                //if (ImGui::BeginCombo(label.c_str(), ((texture) ? texture->GetPath().LocalPath.c_str() : "")))
                //{
                //	static ImGuiTextFilter filter;
                //	/*ImGui::Text("Filter usage:\n"
                //		"  \"\"         display all lines\n"
                //		"  \"xxx\"      display lines containing \"xxx\"\n"
                //		"  \"xxx,yyy\"  display lines containing \"xxx\" or \"yyy\"\n"
                //		"  \"-xxx\"     hide lines containing \"xxx\"");*/
                //	filter.Draw("##Filter");
                //	for (size_t n = 0; n < Textures.size(); n++)
                //	{
                //		if (!filter.PassFilter(Textures[n].LocalPath.c_str()))
                //		{
                //			continue;
                //		}

                //		if (ImGui::Selectable(Textures[n].LocalPath.c_str(), false))
                //		{
                //			if (!Textures[n].LocalPath.empty())
                //			{
                //				MeshMaterial->SetTexture(static_cast<Moonlight::TextureType>(i), ResourceCache::GetInstance().Get<Moonlight::Texture>(Textures[n]));
                //			}
                //			else
                //			{
                //				MeshMaterial->SetTexture(static_cast<Moonlight::TextureType>(i), nullptr);
                //			}
                //			Textures.clear();
                //			break;
                //		}
                //	}
                //	ImGui::EndCombo();
                //}
                //if (texture)
                //{
                //	if (i == static_cast<int>(Moonlight::TextureType::Diffuse))
                //	{
                //	}
                //}
                i++;
            }
            //ImGui::TreePop();
        }

    }
#endif
}
