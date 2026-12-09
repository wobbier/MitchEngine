#pragma once
#include "Camera/ProceduralSkySettings.h"
#include "Graphics/ShaderCommand.h"
#include "Lighting/DirectionalLighting.h"
#include "bgfx/bgfx.h"
#include "bx/math.h"
#include <cstdint>
#include <future>
#include <vector>

namespace Moonlight
{
    struct CameraData;
    class ViewAllocator;

    // Where the sky's bodies are for a date, time and latitude (world: +Y up, +Z north, +X east).
    struct SkyCelestial
    {
        bx::Vec3 Sun = { 0.f, 1.f, 0.f };           // towards the sun
        bx::Vec3 Moon = { 0.f, -1.f, 0.f };         // towards the moon
        bx::Vec3 MoonUp = { 0.f, 0.f, 1.f };        // celestial north across the moon's disc
        bx::Vec3 Equatorial[3] = { { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } };   // the equatorial frame's axes in the world
        bx::Vec3 GalaxyPole = { 0.f, 1.f, 0.f };
        bx::Vec3 GalaxyCentre = { 1.f, 0.f, 0.f };
        float MoonLitFraction = 0.f;                // of the disc we see
        float MoonBrightness = 0.f;                 // Lambert phase law: 1 full, 1/pi at the quarters, 0 new
    };
    SkyCelestial ComputeSkyCelestial( const ProceduralSkySettings& InSettings );

    // Uncovered fraction of a solar disc: handles disjoint, partial, annular and total eclipses.
    float ComputeDiscVisibility( float InSunRadius, float InMoonRadius, float InSeparation );
    struct SolarEclipse
    {
        bx::Vec3 Sun = { 0.f, 1.f, 0.f };
        bx::Vec3 Moon = { 0.f, -1.f, 0.f };
        float SunRadius = 0.004654f;
        float MoonRadius = 0.004520f;
        // World metres. Parallax projects the lunar umbra and penumbra onto scene receivers.
        static constexpr float MoonDistance = 384400000.f;
        float Visibility( const bx::Vec3& InWorldPosition ) const;
        void Uniforms( float OutSun[4], float OutMoon[4], float OutParams[4] ) const;
    };

    // Fraction of a light disc's light (angular radius InRadius, zenith cosine InMu) that reaches
    // InAltitudeKm through the atmosphere (aerosol density InAerosol), zero below the horizon.
    bx::Vec3 ComputeSkyTransmittance( float InAltitudeKm, float InMu, float InAerosol, float InRadius );

    // The procedural sky (Camera background "Procedural Sky"):
    //   - a physically based atmosphere (Rayleigh, Mie and ozone; Hillaire 2020 lookup tables), its
    //     haze set by the turbidity;
    //   - the sun and a phase-lit moon placed by the date, time of day and latitude, and a star field
    //     with the Milky Way turning with the sidereal time;
    //   - raymarched volumetric clouds accumulated over frames at half resolution: cumulus grown as
    //     forms at start-up (on worker threads) and baked into a volume the march steps by, carved
    //     with noise: a layer, cumulus congestus standing up from its base, cumulonimbus towers
    //     toward the horizon and a thin high deck of cirrus.
    // World directions: +Y up, +Z north, +X east. Directional lights follow these bodies for
    // procedural skies unless their source is Manual (authored rotation and colour apply);
    // scenes without a sky-driven directional get automatic shadow-casting lights.
    // What a ProceduralSkySettings::CloudQuality buys: how much of the screen's resolution the
    // clouds' picture has, and how finely a ray through them is marched and lit.
    struct CloudLevels
    {
        float PictureScale = 0.5f;      // of the camera's render size, each way
        float Steps = 128.f;            // iterations a ray is given at most
        float StepLength = 1.f;         // the fine step's length (1 standard; less: finer)
        float LightSteps = 5.f;         // samples toward each light
        float CarvedLightSteps = 2.f;   // of those, the first ones that see the cloud's billows (the rest its form alone)
        float LightStepGrowth = 2.3f;   // each of them is this many times longer than the one before
        float FineDistance = 6.f;       // km from the viewer to which the finest billows are carved

        static constexpr float kStandard = 1.f;
        static CloudLevels For( float InQuality );
    };

    class DynamicSky
    {
    public:
        DynamicSky();
        ~DynamicSky();

        // Per camera, before anything uses the sky this frame: places the sun, moon and stars for the
        // settings and the camera, and works out the light they cast. InTimeSeconds moves the clouds.
        void ApplySettings( const ProceduralSkySettings& InSettings, const CameraData& InCamera, float InTimeSeconds );

        // The camera's sky passes (lookup tables, clouds); before its scene view and environment probe.
        void Prepare( ViewAllocator& InViews, CameraData& InCamera );

        // Draws the sky behind everything already in the depth buffer (submit after the opaque scene),
        // and with SceneUnderClouds lays its clouds over the scene under the layer first.
        void Draw( bgfx::ViewId InView, const CameraData& InCamera );

        // Binds the sky for an environment probe face and returns the program to submit.
        const ShaderCommand& BindCapture();

        // The texture whose blue channel the sun's cloud shadow map is drawn to (the environment
        // BRDF table: see GetCloudShadow), once, before the first ApplySettings.
        void SetCloudShadowTarget( bgfx::TextureHandle InTexture, uint16_t InSize );
        // The cloud shadow map this camera's sun is shaded by, for the lit shaders' u_cloudShadow
        // (Lighting.sh): the world x and z it is centred on, 1 / its width in metres and the world
        // height it was made for. False (and a zero width) when there is none: the sun's light
        // then carries the clouds' shade itself, the same everywhere.
        bool GetCloudShadow( float OutParams[4] ) const;

        const SkyDirectionalLights& GetDirectionalLights() const { return m_directionalLights; }
        const SolarEclipse& GetEclipse() const { return m_eclipse; }
        // Sky ambient for the hemisphere fallback (used until an environment probe is ready).
        const bx::Vec3& GetAmbientSky() const { return m_ambientSky; }
        // Changes whenever the sky looks different enough to recapture an environment probe.
        uint64_t GetEnvironmentKey() const { return m_environmentKey; }
        // How thick the cloud is (0 clear air .. 1) at a world position in metres, under these
        // settings (their ViewerAltitude added) at their AnimationTime: for a game to fog its
        // scene while its camera is inside a cloud, which the sky pass alone can't do (it draws
        // behind the scene). 0 until the cloud noise is ready.
        float SampleCloudDensity( const ProceduralSkySettings& InSettings, const bx::Vec3& InPosition ) const;
        // The most CloudQuality any camera's sky is drawn at (0: as each asks), for the renderer's
        // feature caps: it masks the setting as frames render and leaves the authored value alone.
        void SetMaxCloudQuality( float InMax ) { m_maxCloudQuality = InMax; }


    private:
        struct Noise
        {
            std::vector<uint8_t> Shape;     // kShapeSize^3, R8
            std::vector<uint8_t> Detail;    // kDetailSize^3, RGBA8: billows, finer billows, wisps, a smooth noise
            std::vector<uint8_t> Weather;   // RGBA8: the layer's cover and the heaps' over tens of kilometres, a warp
            // The cloud forms, RG16: how deep inside one of the layer's cumulus each texel lies, and
            // inside a heap. Rank (RGBA16, over the ground): how late each one's cloud there comes up
            // as the cover rises, and where the heap there stands. The tables: what a 0..1 setting gives back of what the ranks
            // took off the forms, and how far it swells them past their full size.
            std::vector<uint16_t> Field;
            std::vector<uint16_t> Rank;
            std::vector<uint8_t> Apart;     // R8: how far each point of the ground is from where another heap's ground begins
            std::vector<float> LayerOffsets;
            std::vector<float> LayerSwell;
            std::vector<float> HeapOffsets;
            std::vector<float> HeapSwell;
            std::vector<uint8_t> High;      // kHighSize^2, RG8: the high deck's cirrus fibres (along +x), its ripples
        };
        static void GenerateNoise( Noise& OutNoise );

        bool EnsureNoise();
        bool CloudsEnabled() const;
        float CloudVisibility( const bx::Vec3& InLightDir ) const;
        float HighCloudOpacity( float InX, float InZ ) const;
        // The clouds' density (0..1) at a point (km) of this camera's sky, and of any sky.
        float CloudDensity( float InX, float InAltitude, float InZ ) const;
        float CloudDensity( const ProceduralSkySettings& InSettings, const float InWind[3], float InX, float InAltitude, float InZ, float InViewerX, float InViewerZ ) const;
        static void WindOffset( const ProceduralSkySettings& InSettings, float InTimeSeconds, float OutWind[3] );
        void UpdateSceneLight();
        void SetCommonUniforms( bool InClouds, const CloudLevels& InLevels );
        void BindTextures( bool InClouds );
        void RenderLuts( ViewAllocator& InViews );
        void RenderClouds( ViewAllocator& InViews, CameraData& InCamera );
        void RenderCloudShadow( ViewAllocator& InViews );
        void ComputeBasis( const CameraData& InCamera, float OutRight[4], float OutUp[4], float OutForward[4], float& OutTanX, float& OutTanY ) const;
        void DrawVeil( bgfx::ViewId InView, const CameraData& InCamera, bgfx::TextureHandle InClouds );

        // Programs (hot reloadable)
        ShaderCommand m_skyProgram;
        ShaderCommand m_transmittanceProgram;
        ShaderCommand m_multiScatterProgram;
        ShaderCommand m_skyViewProgram;
        ShaderCommand m_cloudProgram;
        ShaderCommand m_cloudResolveProgram;
        ShaderCommand m_captureProgram;
        ShaderCommand m_veilProgram;
        ShaderCommand m_shadowProgram;

        // Lookup tables
        bgfx::TextureHandle m_transmittanceLut = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_multiScatterLut = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_skyViewLut = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle m_transmittanceBuffer = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle m_multiScatterBuffer = BGFX_INVALID_HANDLE;
        bgfx::FrameBufferHandle m_skyViewBuffer = BGFX_INVALID_HANDLE;
        float m_lutAerosol = -1.f;          // what the transmittance/multiple scattering tables hold

        // Cloud noise: generated on the background lane (ME-319), uploaded on first use.
        std::future<void> m_noiseTask;
        Noise m_noise;
        bool m_noiseReady = false;
        bgfx::TextureHandle m_shapeTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_detailTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_weatherTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_fieldTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_rankTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_highTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_apartTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_blackTexture = BGFX_INVALID_HANDLE;
        bgfx::TextureHandle m_blackVolume = BGFX_INVALID_HANDLE;

        // Uniforms
        bgfx::UniformHandle u_skySun = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skySunColor = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyMoon = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyMoonColor = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyAtmosphere = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyGround = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyCamera = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyScattering = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyBasisRight = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyBasisUp = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyBasisForward = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyStarsX = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyStarsY = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyStarsZ = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyGalaxy = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyGalaxyCentre = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_skyMoonUp = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_eclipseSun = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_eclipseMoon = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_eclipseParams = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudLayer = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudWind = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudMarch = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudQuality = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudConvection = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudHeaps = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudMotion = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudShadowMap = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudField = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudTowers = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudHistoryRight = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudHistoryUp = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudHistoryForward = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudFrame = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle u_cloudTarget = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_skyTransmittance = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_skyMultiScatter = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_skyView = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_skyClouds = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudHistory = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudHistoryDistance = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudMarched = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudMarchedDistance = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudShape = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudDetail = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudWeather = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudField = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudRank = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudHigh = BGFX_INVALID_HANDLE;
        bgfx::UniformHandle s_cloudApart = BGFX_INVALID_HANDLE;

        // This camera's sky (ApplySettings)
        ProceduralSkySettings m_settings;
        float m_timeSeconds = 0.f;
        bx::Vec3 m_cameraKm = { 0.f, 0.01f, 0.f };   // x, altitude, z
        SkyCelestial m_bodies;
        bx::Vec3 m_sunIlluminance = { 0.f, 0.f, 0.f };
        bx::Vec3 m_moonIlluminance = { 0.f, 0.f, 0.f };
        float m_aerosol = 1.f;
        float m_windOffset[3] = { 0.f, 0.f, 0.f };
        bool m_showsSky = false;                    // the camera's background is this sky
        // The sun's cloud shadow map: where it is drawn, and whether this camera's sun is shaded
        // by it (else by one visibility for the whole scene).
        bgfx::FrameBufferHandle m_cloudShadowBuffer = BGFX_INVALID_HANDLE;
        uint16_t m_cloudShadowSize = 0;
        bool m_cloudShadowActive = false;
        float m_maxCloudQuality = 0.f;
        float m_cameraWorld[3] = { 0.f, 0.f, 0.f };
        SkyDirectionalLights m_directionalLights;
        SolarEclipse m_eclipse;
        bx::Vec3 m_ambientSky = { 0.f, 0.f, 0.f };
        uint64_t m_environmentKey = 0;
    };
}
