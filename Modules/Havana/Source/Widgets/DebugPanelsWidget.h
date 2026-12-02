#pragma once
#include <HavanaWidget.h>
#include "Dementia.h"

#if USING( ME_EDITOR ) && USING( ME_DEBUG_PANELS )

// View > Debug Panels: the panels code registered with DebugPanels (Engine/DebugPanels.h), the
// same ones a game build shows on F4, docked like any other editor window.
class DebugPanelsWidget
    : public HavanaWidget
{
public:
    DebugPanelsWidget();

    void Init() override {}
    void Destroy() override {}
    void Update() override {}
    void Render() override;
};

#endif
