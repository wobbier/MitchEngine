#pragma once
#include "Dementia.h"

#if USING( ME_DEBUG_PANELS )

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The debug panels overlay: one ImGui window of panels that any code registers, a draw function
// each. Game builds (Debug and Release) toggle it with F4 and --debug-panels starts it open; the
// editor shows the same panels in View > Debug Panels. Retail builds, the Profile build included,
// and headless builds have none of it: code that registers a panel guards it with
// USING( ME_DEBUG_PANELS ).
//
//     #if USING( ME_DEBUG_PANELS )
//         DebugPanels::Handle m_panel;   // a member: the panel lives as long as its owner
//         m_panel = DebugPanels::Get().Add( "Audio/Voices", [this]() { ImGui::Text( "%d", Count() ); } );
//     #endif
//
// A panel's path is "Tab/Title": the window has a tab per first part, a collapsing section per
// panel in it, both in name order. A path without a slash goes in the "General" tab. Two panels
// may share a path (two owners of the same kind); both show. Main thread only. A panel's draw
// function may add or remove panels, its own included (a button that ends the owner's scene).
class DebugPanels
{
public:
    using DrawFunction = std::function<void()>;

    // Owns one registration: the panel goes when the handle is destroyed or Reset. Move-only.
    class Handle
    {
    public:
        Handle() = default;
        ~Handle();
        Handle( Handle&& InOther ) noexcept;
        Handle& operator=( Handle&& InOther ) noexcept;
        Handle( const Handle& ) = delete;
        Handle& operator=( const Handle& ) = delete;

        void Reset();
        bool IsValid() const { return m_id != 0; }

    private:
        friend class DebugPanels;
        explicit Handle( uint64_t InId ) : m_id( InId ) {}
        uint64_t m_id = 0;
    };

    static DebugPanels& Get();

    [[nodiscard]] Handle Add( const std::string& InPath, DrawFunction InDraw );

    // The registered panels' paths, sorted (a path twice when two panels share it).
    std::vector<std::string> GetPaths() const;
    size_t GetCount() const;

    // Draws every panel into the current ImGui window: the tab bar and the sections. The editor's
    // widget calls this inside its own window; UpdateAndDraw inside the overlay's.
    void DrawPanels();

    // Game builds, once a frame inside the ImGui frame: the toggle key's press and, while open, the
    // overlay window.
    void UpdateAndDraw( bool InTogglePressed );
    bool IsOpen() const { return m_open; }
    void SetOpen( bool InOpen ) { m_open = InOpen; }

private:
    DebugPanels() = default;
    void Remove( uint64_t InId );
    void Sweep();

    struct Panel
    {
        uint64_t Id = 0;
        std::string Tab;
        std::string Title;
        std::string Path;
        DrawFunction Draw;
        bool Removed = false;
    };
    // Pointers, so a panel added mid-draw can't move the one whose function is running.
    std::vector<std::unique_ptr<Panel>> m_panels;
    uint64_t m_nextId = 1;
    // A draw in progress: removals are marked and swept after it, so a panel can remove itself.
    int m_drawDepth = 0;
    bool m_open = false;
    bool m_startupChecked = false;
};

#endif
