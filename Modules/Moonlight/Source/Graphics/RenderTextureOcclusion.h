#pragma once
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Moonlight
{
    // ME-422: whether the draws that showed a render texture were all hidden behind other geometry.
    //
    // ME-406 skips a render texture camera when nothing drawn lately bound its image, but "drawn"
    // there means "passed the CPU frustum cull": a screen inside the frustum and hidden behind a
    // crowd still counts. The renderer wraps each such draw (a colour draw outside render texture
    // cameras whose bindings include a render texture) in a GPU occlusion query and reports it
    // here: Open when it submits the draw, Resolve when the GPU's answer arrives a few frames later.
    // Texture::IsShown then leaves out a texture whose draws were all hidden.
    //
    // This class is only the bookkeeping, with no GPU calls, so it can be tested on its own. It is
    // conservative: anything it cannot prove hidden counts as seen.
    // - A frame's verdict for a texture is known once the frame is over (the next BeginFrame) and
    //   every query that frame opened for it has resolved. Hidden only when all of them saw no
    //   samples. A draw that bound the texture without a query (the GPU-culled path's indirect
    //   draws, particles, decals, UI) is tracked by Texture, which then counts it as seen anyway.
    // - The newest settled verdict holds until a newer one settles; frames still waiting for the
    //   GPU don't change it. So a screen that comes out from behind something shows a stale image
    //   for as many frames as the answers take (two or three, with bgfx's render thread).
    // - A hidden verdict only stands while the cameras look from where they did when it was
    //   measured (AddViewer: the same number of cameras, each within kViewerMove metres,
    //   kViewerTurnCos and kViewerZoom of one of the poses then), while it is at most
    //   kMaxVerdictAge frames old, and while no later frame that drew the texture has waited more
    //   than kMaxAnswerFrames for its answers (a GPU running late). SetUpcomingViewer adds the
    //   pose the main camera is about to render from, so a cut voids hidden verdicts before its
    //   first frame renders.
    // - Queries that never answer expire as visible after kMaxPendingFrames frames.
    class RenderTextureOcclusion
    {
    public:
        // A camera whose draws took queries this frame (not a render texture camera): where it
        // looked from.
        struct Viewer
        {
            float Position[3] = { 0.f, 0.f, 0.f };
            float Front[3] = { 0.f, 0.f, 1.f };
            // The vertical field of view in degrees, or the orthographic size.
            float Scale = 45.f;
            bool Orthographic = false;
        };

        static constexpr uint32_t kMaxPendingFrames = 8;
        static constexpr uint32_t kMaxVerdictAge = 5;
        static constexpr uint32_t kMaxAnswerFrames = 3;
        // Queries one frame may open, and all that may wait at once (bgfx has 256 handles).
        static constexpr uint32_t kMaxQueriesPerFrame = 32;
        static constexpr uint32_t kMaxPendingQueries = 192;
        static constexpr uint32_t kMaxTexturesPerQuery = 4;
        static constexpr float kViewerMove = 0.25f;
        static constexpr float kViewerTurnCos = 0.99939f;   // 2 degrees
        static constexpr float kViewerZoom = 0.02f;         // 2% of the field of view or size

        // The renderer's own instance; Texture::IsShown asks it.
        static RenderTextureOcclusion& Get();

        // A new frame starts: the one before it is over (its verdicts can settle), and queries
        // older than kMaxPendingFrames expire as visible.
        void BeginFrame( uint32_t InFrame );
        void AddViewer( const Viewer& InViewer );
        // Where the main camera will render the next frame from (CameraCore, before it decides the
        // render texture cameras), or null for none. Cleared by BeginFrame.
        void SetUpcomingViewer( const Viewer* InViewer );
        // A query covers a draw that bound these textures (up to kMaxTexturesPerQuery) this frame.
        // Returns its ticket, or 0 when the frame or the pool is full (the draw then counts as seen).
        uint32_t Open( const uint16_t* InTextures, uint32_t InCount );
        // The GPU's answer for a ticket: any samples passed or not. Unknown tickets are ignored.
        void Resolve( uint32_t InTicket, bool InVisible );
        // Whether the newest settled verdict says every draw of InTexture was hidden, and still
        // stands (see above). False for a texture no query has covered.
        bool IsHidden( uint16_t InTexture ) const;
        // Forgets every frame, ticket and verdict (the mechanism switched off, or a test).
        void Reset();
        // Forgets InTexture's verdict (its handle now belongs to another texture).
        void Forget( uint16_t InTexture );

        uint32_t GetPendingCount() const;
        uint32_t GetFrame() const;

    private:
        struct TextureState
        {
            uint16_t Texture = 0;
            uint16_t Pending = 0;
            bool Visible = false;
        };
        struct FrameRecord
        {
            uint32_t Frame = 0;
            uint32_t Queries = 0;
            bool Over = false;
            std::vector<Viewer> Viewers;
            std::vector<TextureState> Textures;
        };
        struct Ticket
        {
            uint32_t Id = 0;
            uint32_t Frame = 0;
            uint16_t Textures[kMaxTexturesPerQuery] = {};
            uint8_t Count = 0;
        };
        struct Verdict
        {
            uint32_t Frame = 0;
            bool Hidden = false;
            std::vector<Viewer> Viewers;
        };

        FrameRecord* FindFrame( uint32_t InFrame );
        void ResolveLocked( const Ticket& InTicket, bool InVisible );
        void Settle();
        static bool SameViewer( const Viewer& InA, const Viewer& InB );
        static bool SameViewers( const std::vector<Viewer>& InA, const std::vector<Viewer>& InB );

        mutable std::mutex m_mutex;
        uint32_t m_frame = 0;
        bool m_started = false;
        bool m_hasUpcoming = false;
        Viewer m_upcoming;
        uint32_t m_nextTicket = 1;
        std::vector<FrameRecord> m_frames;
        std::vector<Ticket> m_tickets;
        std::unordered_map<uint16_t, Verdict> m_verdicts;
    };
}
