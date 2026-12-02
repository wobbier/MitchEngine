#include "PCH.h"
#include "Engine/DebugPanels.h"

#if USING( ME_DEBUG_PANELS )

#include "Core/CommandLine.h"
#include <imgui.h>
#include <algorithm>
#include <optick.h>


DebugPanels::Handle::~Handle()
{
    Reset();
}


DebugPanels::Handle::Handle( Handle&& InOther ) noexcept
    : m_id( InOther.m_id )
{
    InOther.m_id = 0;
}


DebugPanels::Handle& DebugPanels::Handle::operator=( Handle&& InOther ) noexcept
{
    if( this != &InOther )
    {
        Reset();
        m_id = InOther.m_id;
        InOther.m_id = 0;
    }
    return *this;
}


void DebugPanels::Handle::Reset()
{
    if( m_id != 0 )
    {
        DebugPanels::Get().Remove( m_id );
        m_id = 0;
    }
}


DebugPanels& DebugPanels::Get()
{
    static DebugPanels instance;
    return instance;
}


DebugPanels::Handle DebugPanels::Add( const std::string& InPath, DrawFunction InDraw )
{
    auto panel = std::make_unique<Panel>();
    panel->Id = m_nextId++;
    panel->Path = InPath;
    const size_t slash = InPath.find( '/' );
    if( slash == std::string::npos )
    {
        panel->Tab = "General";
        panel->Title = InPath;
    }
    else
    {
        panel->Tab = InPath.substr( 0, slash );
        panel->Title = InPath.substr( slash + 1 );
    }
    panel->Draw = std::move( InDraw );
    const uint64_t id = panel->Id;
    m_panels.push_back( std::move( panel ) );
    return Handle( id );
}


void DebugPanels::Remove( uint64_t InId )
{
    for( auto& panel : m_panels )
    {
        if( panel->Id == InId )
        {
            panel->Removed = true;
        }
    }
    Sweep();
}


void DebugPanels::Sweep()
{
    if( m_drawDepth > 0 )
    {
        return;
    }
    m_panels.erase( std::remove_if( m_panels.begin(), m_panels.end(), []( const std::unique_ptr<Panel>& InPanel ) { return InPanel->Removed; } ), m_panels.end() );
}


std::vector<std::string> DebugPanels::GetPaths() const
{
    std::vector<std::string> paths;
    for( const auto& panel : m_panels )
    {
        if( !panel->Removed )
        {
            paths.push_back( panel->Path );
        }
    }
    std::sort( paths.begin(), paths.end() );
    return paths;
}


size_t DebugPanels::GetCount() const
{
    return static_cast<size_t>( std::count_if( m_panels.begin(), m_panels.end(), []( const std::unique_ptr<Panel>& InPanel ) { return !InPanel->Removed; } ) );
}


void DebugPanels::DrawPanels()
{
    OPTICK_EVENT( "DebugPanels::DrawPanels" );
    // The panels as they stand now, in tab then title order; any added while drawing show next frame.
    std::vector<Panel*> order;
    order.reserve( m_panels.size() );
    for( const auto& panel : m_panels )
    {
        if( !panel->Removed )
        {
            order.push_back( panel.get() );
        }
    }
    if( order.empty() )
    {
        ImGui::TextDisabled( "No panels registered." );
        return;
    }
    std::stable_sort( order.begin(), order.end(), []( const Panel* InA, const Panel* InB ) {
        if( InA->Tab != InB->Tab ) return InA->Tab < InB->Tab;
        return InA->Title < InB->Title;
    } );

    ++m_drawDepth;
    if( ImGui::BeginTabBar( "##DebugPanelTabs", ImGuiTabBarFlags_FittingPolicyScroll ) )
    {
        size_t first = 0;
        while( first < order.size() )
        {
            size_t end = first;
            while( end < order.size() && order[end]->Tab == order[first]->Tab )
            {
                ++end;
            }
            if( ImGui::BeginTabItem( order[first]->Tab.c_str() ) )
            {
                int sharedPath = 0;
                for( size_t i = first; i < end; ++i )
                {
                    Panel* panel = order[i];
                    // Sections keep their open state by path, across owners coming and going.
                    sharedPath = ( i > first && order[i - 1]->Title == panel->Title ) ? sharedPath + 1 : 0;
                    if( panel->Removed )
                    {
                        continue;
                    }
                    ImGui::PushID( panel->Path.c_str() );
                    ImGui::PushID( sharedPath );
                    if( ImGui::CollapsingHeader( panel->Title.c_str(), ImGuiTreeNodeFlags_DefaultOpen ) && panel->Draw )
                    {
                        ImGui::Indent( ImGui::GetStyle().IndentSpacing * 0.5f );
                        panel->Draw();
                        ImGui::Unindent( ImGui::GetStyle().IndentSpacing * 0.5f );
                    }
                    ImGui::PopID();
                    ImGui::PopID();
                }
                ImGui::EndTabItem();
            }
            first = end;
        }
        ImGui::EndTabBar();
    }
    --m_drawDepth;
    Sweep();
}


void DebugPanels::UpdateAndDraw( bool InTogglePressed )
{
    if( !m_startupChecked )
    {
        m_startupChecked = true;
        m_open = m_open || CommandLine::Has( "--debug-panels" );
    }
    if( InTogglePressed )
    {
        m_open = !m_open;
    }
    if( !m_open )
    {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 size( 420.f, std::min( 560.f, viewport->Size.y - 40.f ) );
    ImGui::SetNextWindowPos( ImVec2( viewport->Pos.x + viewport->Size.x - size.x - 20.f, viewport->Pos.y + 20.f ), ImGuiCond_FirstUseEver );
    ImGui::SetNextWindowSize( size, ImGuiCond_FirstUseEver );
    if( ImGui::Begin( "Debug Panels (F4)###DebugPanels", &m_open ) )
    {
        DrawPanels();
    }
    ImGui::End();
}

#endif
