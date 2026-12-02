#include "PCH.h"
#include <algorithm>
#include "CameraCore.h"
#include "Components/Camera.h"
#include "Components/Cameras/CameraSway.h"
#include "Engine/Engine.h"
#include "Window/IWindow.h"
#include "Math/Frustrum.h"
#include "Camera/CameraData.h"
#include "Renderer.h"
#include "Graphics/RenderTextureOcclusion.h"
#include "Mathf.h"
#include "Components/Graphics/PostProcess.h"
#include "Graphics/Texture.h"
#include <utility>

CameraCore::CameraCore() : Base( ComponentFilter().Requires<Camera>().Requires<Transform>() )
{
    SetIsSerializable( false );
    DefaultCamera = new Camera();
}

CameraCore::~CameraCore()
{
    // Its world (if it still has one) mustn't keep the default camera as main or fallback.
    ForgetDefaultCamera();
    delete DefaultCamera;
}

void CameraCore::Init()
{
    // The world's main camera starts as this core's default camera, which it falls back to when
    // its main camera goes (ME-297: SingletonCamera, per world). Scene loads come back here.
    SingletonCamera& main = GetWorld().Singleton<SingletonCamera>();
    main.Fallback = DefaultCamera;
    main.SetMain( *DefaultCamera );
}

void CameraCore::OnRemovedFromWorld()
{
    ForgetDefaultCamera();
}

void CameraCore::ForgetDefaultCamera()
{
    if( SingletonCamera* main = GameWorld ? GameWorld->FindSingleton<SingletonCamera>() : nullptr )
    {
        main->Forget( *DefaultCamera );
    }
}

void CameraCore::Update( const UpdateContext& inUpdateContext )
{
}


void CameraCore::OnStart()
{
    m_running = true;
    for( Entity& entity : GetEntities() )
    {
        entity.GetComponent<Camera>().ResetSkyClock();
    }
}


void CameraCore::OnStop()
{
    m_running = false;
    for( Entity& entity : GetEntities() )
    {
        entity.GetComponent<Camera>().ResetSkyClock();
        if( CameraSway* sway = entity.TryGetComponent<CameraSway>() )
        {
            sway->Reset();
        }
    }
}


void CameraCore::LateUpdate( const UpdateContext& inUpdateContext )
{
    OPTICK_CATEGORY( "CameraCore::Update", Optick::Category::Camera );
    auto Cameras = GetEntities();
    BGFXRenderer* renderer = inUpdateContext.GetSystem<BGFXRenderer>();
    Vector2 windowSize = GetEngine().GetWindow()->GetSize();
    CommandCache<Moonlight::CameraData>& cameraCache = renderer->GetCameraCache();
    // This world's main camera (ME-297).
    Camera* mainCamera = Camera::GetMain( &GetWorld() );
    // ME-323: another world is on screen: nothing of this one's renders.
    if( !m_presented )
    {
        for( auto& InEntity : Cameras )
        {
            if( Moonlight::CameraData* data = cameraCache.Get( InEntity.GetComponent<Camera>().m_id ) )
            {
                data->IsMain = false;
                data->ShouldRender = false;
            }
        }
        m_wasHidden = true;
        return;
    }
    const bool unhide = std::exchange( m_wasHidden, false );

    // Render texture turns (ME-407) and the unseen window (ME-406), from every render texture camera.
    ++m_textureFrame;
    m_turns.clear();
    int longestInterval = 1;
    for( auto& InEntity : Cameras )
    {
        Camera& camera = InEntity.GetComponent<Camera>();
        if( camera.RendersToTexture() )
        {
            const int interval = std::max( camera.UpdateInterval, 1 );
            longestInterval = std::max( longestInterval, interval );
            m_turns.push_back( { interval, camera.TargetTexture.GetLocalPathString(), InEntity.GetGUID(), &camera, 0 } );
        }
    }
    AssignRenderTextureTurns( m_turns );
    for( const RenderTextureTurn& turn : m_turns )
    {
        turn.Owner->m_turnSlot = turn.Slot;
    }
    const bool skipUnseen = renderer->SkipUnseenRenderTextures;
    const uint32_t unseenWindow = UnseenFrameWindow( longestInterval );
    // ME-422: where the main camera renders from this frame, so a cut voids the occlusion
    // verdicts measured from the old shot before the render texture cameras are decided.
    {
        Moonlight::RenderTextureOcclusion::Viewer upcoming;
        bool hasUpcoming = false;
        for( auto& InEntity : Cameras )
        {
            Camera& camera = InEntity.GetComponent<Camera>();
            if( camera.IsMain() && !camera.RendersToTexture() )
            {
                Transform& transform = InEntity.GetComponent<Transform>();
                const Vector3 position = transform.GetWorldPosition();
                const Vector3 front = transform.Front();
                upcoming.Position[0] = position.x;
                upcoming.Position[1] = position.y;
                upcoming.Position[2] = position.z;
                upcoming.Front[0] = front.x;
                upcoming.Front[1] = front.y;
                upcoming.Front[2] = front.z;
                upcoming.Orthographic = camera.Projection == Moonlight::ProjectionType::Orthographic;
                upcoming.Scale = upcoming.Orthographic ? camera.OrthographicSize : camera.GetFOV();
                hasUpcoming = true;
                break;
            }
        }
        Moonlight::RenderTextureOcclusion::Get().SetUpcomingViewer( hasUpcoming ? &upcoming : nullptr );
    }

    for( auto& InEntity : Cameras )
    {
        // Get our components that our Core required
        Camera& CameraComponent = InEntity.GetComponent<Camera>();
        Transform& TransformComponent = InEntity.GetComponent<Transform>();
        // Render texture cameras render at their target's size (null until it has loaded). Resolved
        // for every camera, so clearing the field lets the texture go.
        Moonlight::Texture* resolved = CameraComponent.ResolveTargetTexture();
        const bool toTexture = CameraComponent.RendersToTexture();
        Moonlight::Texture* target = toTexture ? resolved : nullptr;

#if USING( ME_EDITOR )
        // The editor sizes the main camera to the Game View panel; only fall back to the window
        // until it has, otherwise the two fight and the camera renders with the window's size.
        if( CameraComponent.IsMain() && CameraComponent.OutputSize.IsZero() )
#else
        if( CameraComponent.IsMain() )
#endif
        {
            CameraComponent.OutputSize = windowSize;
        }
        else if( toTexture )
        {
            if( target )
            {
                CameraComponent.OutputSize = Vector2( static_cast<float>( target->mWidth ), static_cast<float>( target->mHeight ) );
            }
        }
        else if( CameraComponent.MatchMainCamera && mainCamera )
        {
            // Screen-space views (PortalMaterial) line up pixel for pixel with the main camera and share
            // its background.
            CameraComponent.OutputSize = mainCamera->OutputSize;
            CameraComponent.m_FOV = mainCamera->m_FOV;
            CameraComponent.Far = mainCamera->Far;
            CameraComponent.Projection = mainCamera->Projection;
            CameraComponent.OrthographicSize = mainCamera->OrthographicSize;
            CameraComponent.ClearType = mainCamera->ClearType;
            CameraComponent.ClearColor = mainCamera->ClearColor;
            CameraComponent.Skybox = mainCamera->Skybox;
            CameraComponent.ProceduralSky = mainCamera->ProceduralSky;
        }
        else if( CameraComponent.Overlay )
        {
            // Overlays composite over the main camera's image pixel for pixel.
            CameraComponent.OutputSize = mainCamera ? mainCamera->OutputSize : windowSize;
        }
        else if( CameraComponent.HasPartialViewport() )
        {
            // Split screen cameras share the main camera's output, so size from it.
            CameraComponent.OutputSize = mainCamera ? mainCamera->OutputSize : windowSize;
        }

        Moonlight::CameraData* CamData = cameraCache.Get( CameraComponent.m_id );
        if( CamData )
        {
            // The viewport reapplies its override after camera updates. Cameras switched out of
            // Game View return to lit rendering (for example when used as a render texture).
            CamData->Shading = Moonlight::ViewShadingMode::Lit;
            CamData->ViewOptions = Moonlight::ViewRenderOptions();
            CamData->Position = TransformComponent.GetWorldPosition();
            CamData->Front = TransformComponent.Front();
            CamData->Up = TransformComponent.Up();
            if( CameraSway* sway = InEntity.TryGetComponent<CameraSway>() )
            {
                if( m_running && sway->IsEnabled() )
                {
                    sway->Advance( inUpdateContext.GetDeltaTime() );
                    Quaternion rotation = TransformComponent.GetWorldRotation();
                    sway->Apply( CamData->Position, rotation );
                    CamData->Front = rotation * Vector3::Front;
                    CamData->Up = rotation * Vector3::Up;
                }
                else
                {
                    sway->Reset();
                }
            }
            const Vector2 viewportSize = CameraComponent.GetViewportSize();
            CamData->OutputSize = { Mathf::Abs( viewportSize.x ), Mathf::Abs( viewportSize.y ) };
            CamData->Viewport = CameraComponent.HasPartialViewport() ? CameraComponent.Viewport.InternalVector : glm::vec4( 0.f, 0.f, 1.f, 1.f );

            CamData->FOV = CameraComponent.GetFOV();
            CamData->Near = CameraComponent.Near;
            CamData->Far = CameraComponent.Far;
            CamData->Skybox = CameraComponent.Skybox;
            CamData->ClearColor = CameraComponent.ClearColor;
            CamData->ClearType = CameraComponent.ClearType;
            if( !m_running ) CameraComponent.ResetSkyClock();
            CamData->ProceduralSky = CameraComponent.GetSkySettings( m_running ? inUpdateContext.GetDeltaTime() : 0.f );
            CamData->Projection = CameraComponent.Projection;
            CamData->OrthographicSize = CameraComponent.OrthographicSize;
            CamData->IsMain = CameraComponent.IsMain();
            CamData->Overlay = CameraComponent.Overlay && !CamData->IsMain && !toTexture;
            CamData->OverlayFade = glm::vec2( CameraComponent.OverlayFadeStart, CameraComponent.OverlayFadeEnd );
            CamData->OverlayDarkOpacity = std::clamp( CameraComponent.OverlayDarkOpacity, 0.f, 1.f );
            CamData->OverlayOpacity = std::clamp( CameraComponent.OverlayOpacity, 0.f, 1.f );
            CamData->OverlayTopFade = std::clamp( CameraComponent.OverlayTopFade, 0.f, 1.f );
            CamData->CullingMask = CameraComponent.CullingMask;
            const PostProcess* post = InEntity.TryGetComponent<PostProcess>();
            CamData->Post = ( post && post->IsEnabled() ) ? post->ToSettings() : Moonlight::PostProcessSettings();
            CamData->SunShadows = CameraComponent.SunShadows;
            CamData->AmbientOcclusion = CameraComponent.AmbientOcclusion;
            CamData->VolumetricFog = CameraComponent.VolumetricFog;
            CamData->RenderScale = CameraComponent.RenderScale;
            CamData->Upscale = CameraComponent.Upscale;
            CamData->UpscaleSharpness = CameraComponent.UpscaleSharpness;
            CamData->DynamicResolution = CameraComponent.DynamicResolution;
            CamData->DynamicMinScale = CameraComponent.DynamicMinScale;
            CamData->DynamicTargetMs = CameraComponent.DynamicTargetMs;
            CamData->PixelPerfect = CameraComponent.PixelPerfect;
            if( CameraComponent.PixelPerfect )
            {
                uint32_t pixelFactor = 1;
                uint32_t pixelWidth = 1;
                uint32_t pixelHeight = 1;
                CameraComponent.GetPixelPerfectSize( pixelFactor, pixelWidth, pixelHeight );
                CamData->RenderScale = 1.f / static_cast<float>( pixelFactor );
                CamData->Upscale = Moonlight::UpscaleFilter::Pixel;
                CamData->DynamicResolution = false;
            }
            CamData->Target = target ? CameraComponent.m_target : nullptr;
            CamData->MirrorMain = toTexture && CameraComponent.MirrorMainCamera;
            if( unhide && !toTexture )
            {
                // Back on screen after another world's turn (a render texture camera keeps its schedule).
                CamData->ShouldRender = true;
            }
            CamData->TargetOrder = InEntity.GetGUID();
            CamData->RenderDeltaSeconds = 0.f;
            if( toTexture )
            {
                // Render textures render on their own schedule, counted in frames so captures stay
                // deterministic: on their turn every UpdateInterval frames (cameras sharing an
                // interval take turns, ME-407), and at once for a new or recreated target. Without a
                // target there's nothing to render into.
                CamData->ShouldRender = false;
                CameraComponent.m_secondsSinceRender += inUpdateContext.GetDeltaTime();
                if( target )
                {
                    const bool retarget = target != CameraComponent.m_scheduledTarget || target->GetRenderTargetRevision() != CameraComponent.m_targetRevision;
                    // ME-406: nothing drawn lately showed this image (a screen out of every shot),
                    // so skip it. Once something draws it again it renders at once, so it shows a
                    // stale image for a frame at most.
                    const bool unseen = skipUnseen && !retarget && !CameraComponent.RenderWhenUnseen
                        && !Moonlight::Texture::IsShown( target->TexHandle, unseenWindow );
                    bool render = false;
                    if( retarget )
                    {
                        render = true;
                    }
                    else if( unseen )
                    {
                        CameraComponent.m_skippedUnseen = true;
                    }
                    else if( CameraComponent.m_skippedUnseen )
                    {
                        render = true;
                    }
                    else
                    {
                        render = IsRenderTextureTurn( m_textureFrame, CameraComponent.m_turnSlot, std::max( CameraComponent.UpdateInterval, 1 ) );
                    }
                    if( render )
                    {
                        CamData->ShouldRender = true;
                        CamData->RenderDeltaSeconds = CameraComponent.m_secondsSinceRender;
                        CameraComponent.m_secondsSinceRender = 0.f;
                        CameraComponent.m_skippedUnseen = false;
                        CameraComponent.m_scheduledTarget = target;
                        CameraComponent.m_targetRevision = target->GetRenderTargetRevision();
                    }
                }
                // Nothing editor-only or screen-only belongs in a texture.
                CamData->ViewOptions.DebugDraw = false;
                CamData->ViewOptions.GameUI = false;
                CameraComponent.m_renderedToTexture = true;
            }
            else if( CameraComponent.m_renderedToTexture )
            {
                // Back to an ordinary camera (target cleared, or made current: the Game View then
                // decides for the current camera every frame).
                CamData->ShouldRender = true;
                CameraComponent.m_renderedToTexture = false;
                CameraComponent.m_scheduledTarget = nullptr;
            }
            //CamData.CameraFrustum = CameraComponent.CameraFrustum;

            Vector3 eye = { CamData->Position.x, CamData->Position.y, CamData->Position.z };
            if( CameraComponent.PixelPerfect && CameraComponent.PixelSnap && CameraComponent.PixelsPerUnit > 0.f && CameraComponent.Projection == Moonlight::ProjectionType::Orthographic )
            {
                // Whole texels only: the view moves in steps of a texel's world size.
                const Vector3 right = CamData->Up.Cross( CamData->Front );
                eye = Moonlight::SnapToTexelGrid( eye, right, CamData->Up, 1.f / CameraComponent.PixelsPerUnit );
                CamData->Position = eye;
            }
            Vector3 at = { eye.x + CamData->Front.x, eye.y + CamData->Front.y, eye.z + CamData->Front.z };
            Vector3 up = { CamData->Up.x, CamData->Up.y, CamData->Up.z };

            Frustum& camFrustum = CameraComponent.CameraFrustum;
            //bx::mtxProj( &CameraComponent.WorldToCamera.GetInternalMatrix()[0][0], CameraComponent.GetFOV(), float( CameraComponent.OutputSize.x ) / float( CameraComponent.OutputSize.y ), std::max( CameraComponent.Near, 1.f ), CameraComponent.Far, bgfx::getCaps()->homogeneousDepth );
            CamData->View = glm::lookAtLH( eye.InternalVector, at.InternalVector, up.InternalVector );
            if( CameraComponent.m_hasClipPlane )
            {
                // The world plane in view space, visible side positive. A camera in front of the
                // plane would clip what it should see, so it renders normally instead.
                const glm::mat4& view = CamData->View.GetInternalMatrix();
                const glm::vec3 normal = glm::normalize( glm::mat3( view ) * CameraComponent.m_clipNormal.InternalVector );
                const glm::vec3 point = glm::vec3( view * glm::vec4( CameraComponent.m_clipPoint.InternalVector, 1.f ) );
                const glm::vec4 plane( normal, -glm::dot( normal, point ) );
                CameraComponent.isOblique = plane.w < 0.f;
                CameraComponent.ObliqueMatData = plane;
            }
            CamData->IsOblique = CameraComponent.isOblique;
            CamData->ObliqueData = CameraComponent.ObliqueMatData;


            //Matrix4 testMatrix;
            //bx::mtxProj( &testMatrix.GetInternalMatrix()[0][0], CamData->FOV, float( CamData->OutputSize.x ) / float( CamData->OutputSize.y ), std::max( CamData->Near, 0.01f ), CamData->Far, bgfx::getCaps()->homogeneousDepth );
            CamData->ProjectionMatrix = CameraComponent.GetProjectionMatrix();
            camFrustum.Update( CamData->ProjectionMatrix, CamData->View, CamData->FOV, CamData->OutputSize, CamData->Near, CamData->Far );
            CamData->ViewFrustum = camFrustum;


            //Matrix4 testMatrix;
            //camFrustum.Update( testMatrix, CamData->View, CameraComponent.GetFOV(), CameraComponent.OutputSize, CameraComponent.Near, CameraComponent.Far );
            //CamData->ViewFrustum = camFrustum;
            //CamData->ProjectionMatrix = testMatrix;


            CameraComponent.WorldToCamera = CamData->View;// CamData->ProjectionMatrix.GetInternalMatrix()* CamData->View.GetInternalMatrix();
            cameraCache.Update( CameraComponent.m_id, *CamData );
        }
    }
}

void CameraCore::OnEntityAdded( Entity& NewEntity )
{
    // A render texture camera never takes over the screen by itself.
    if( Camera::GetMain( &GetWorld() ) == DefaultCamera && !NewEntity.GetComponent<Camera>().HasTargetTexture() )
    {
        NewEntity.GetComponent<Camera>().SetCurrent();
    }
    auto& renderer = GetEngine().GetRenderer();
    Moonlight::CameraData camData = CreateCameraData( NewEntity.GetComponent<Transform>(), NewEntity.GetComponent<Camera>() );
    unsigned int id = renderer.GetCameraCache().Push( camData );
    NewEntity.GetComponent<Camera>().m_id = id;
    // No targets yet: the renderer creates them at the size it first draws the camera at. Built
    // here at a guessed size, they were built twice, and bgfx only frees a framebuffer once the
    // frame using it is done, so a scene with several cameras ran out of its fixed pool.
}

Moonlight::CameraData CameraCore::CreateCameraData( Transform& InTransform, Camera& InCamera )
{
    Moonlight::CameraData CamData;

    CamData.Position = InTransform.GetWorldPosition();
    CamData.Front = InTransform.Front();
    CamData.Up = InTransform.Up();
    if( InCamera.OutputSize.IsZero() )
    {
        InCamera.OutputSize = GetEngine().GetWindow()->GetSize();
    }
    CamData.OutputSize = InCamera.OutputSize;
    CamData.FOV = InCamera.GetFOV();
    CamData.Near = InCamera.Near;
    CamData.Far = InCamera.Far;
    CamData.Skybox = InCamera.Skybox;
    CamData.ClearColor = InCamera.ClearColor;
    CamData.ClearType = InCamera.ClearType;
    CamData.ProceduralSky = InCamera.GetSkySettings();
    CamData.Projection = InCamera.Projection;
    CamData.OrthographicSize = InCamera.OrthographicSize;
    CamData.IsMain = InCamera.IsMain();

    //Vector3 Right = CamData.Front.Cross(Vector3::Up).Normalized();
    //Vector3 Up = CamData.Front.Cross(Right).Normalized();

    //CamData.CameraFrustum = InCamera.CameraFrustum;
    CamData.Buffer = new Moonlight::FrameBuffer( static_cast<uint32_t>( CamData.OutputSize.x ), static_cast<uint32_t>( CamData.OutputSize.y ) );

    return CamData;
}

void CameraCore::OnEntityRemoved( Entity& InEntity )
{
    Camera& camera = InEntity.GetComponent<Camera>();
    const unsigned int id = camera.m_id;
    if( Moonlight::CameraData* camData = GetEngine().GetRenderer().GetCameraCache().Get( id ) )
    {
        delete camData->Buffer;
        camData->Buffer = nullptr;
        GetEngine().GetRenderer().GetCameraCache().Pop( id );
    }
    // The slot goes to the next camera added: this one (deactivated, perhaps still current) has none.
    camera.m_id = ~0u;
    // A current camera that left the world hands the screen back to the default one; the next
    // camera added takes over from it (OnEntityAdded).
    SingletonCamera* main = GetWorld().FindSingleton<SingletonCamera>();
    if( main && main->GetMain() == &camera && DefaultCamera )
    {
        main->SetMain( *DefaultCamera );
    }
}


void CameraCore::AssignRenderTextureTurns( std::vector<RenderTextureTurn>& InOutTurns )
{
    std::sort( InOutTurns.begin(), InOutTurns.end(), []( const RenderTextureTurn& InA, const RenderTextureTurn& InB ) {
        if( InA.Interval != InB.Interval ) return InA.Interval < InB.Interval;
        if( InA.Target != InB.Target ) return InA.Target < InB.Target;
        return InA.Guid < InB.Guid;
    } );
    // Slots count up within each interval and wrap past it: with more cameras than frames in the
    // interval some share a frame, as evenly as they can.
    for( size_t i = 0; i < InOutTurns.size(); ++i )
    {
        const bool first = i == 0 || InOutTurns[i - 1].Interval != InOutTurns[i].Interval;
        const int previous = first ? -1 : InOutTurns[i - 1].Slot;
        InOutTurns[i].Slot = ( previous + 1 ) % std::max( InOutTurns[i].Interval, 1 );
    }
}


bool CameraCore::IsRenderTextureTurn( uint64_t InFrame, int InSlot, int InInterval )
{
    const uint64_t interval = static_cast<uint64_t>( std::max( InInterval, 1 ) );
    return ( InFrame + static_cast<uint64_t>( std::max( InSlot, 0 ) ) ) % interval == 0;
}
