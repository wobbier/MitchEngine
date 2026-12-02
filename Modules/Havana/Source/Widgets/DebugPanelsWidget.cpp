#include "Widgets/DebugPanelsWidget.h"

#if USING( ME_EDITOR ) && USING( ME_DEBUG_PANELS )

#include "Engine/DebugPanels.h"
#include <imgui.h>


DebugPanelsWidget::DebugPanelsWidget()
    : HavanaWidget( "Debug Panels" )
{
    IsOpen = false;
}


void DebugPanelsWidget::Render()
{
    if( !IsOpen )
    {
        return;
    }
    if( ImGui::Begin( Name.c_str(), &IsOpen ) )
    {
        DebugPanels::Get().DrawPanels();
    }
    ImGui::End();
}

#endif
