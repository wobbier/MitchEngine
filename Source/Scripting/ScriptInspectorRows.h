#pragma once

#include <cstdint>
#include <string>
#include "Reflection/Reflection.h"

// The editor installs richer implementations of the script inspector's rows here (ReflectionUI's
// entity and asset rows, with hierarchy/browser drag-drop, select and pick, and its number row).
// The engine-side bindings fall back to plain rows when nothing is installed, so game-tools
// builds still draw something sensible.
namespace ScriptInspectorRows
{
    using EntityRowFn = bool ( * )( const char* InLabel, uint64_t& InOutGuid );
    using AssetRowFn = bool ( * )( const char* InLabel, std::string& InOutPath, const char* InExtensions );
    // A C# number field with [Unit], [LogRange] or [Widget] (ME-341). InField carries what the
    // attributes say (FieldUnit, the ranges, LogScale, Widget), as a reflected C++ field would.
    enum class NumberKind { Float, Double, Int };
    using NumberRowFn = bool ( * )( const char* InLabel, double& InOutValue, NumberKind InKind, const Reflection::FieldInfo& InField );

    inline EntityRowFn EntityRow = nullptr;
    inline AssetRowFn AssetRow = nullptr;
    inline NumberRowFn NumberRow = nullptr;
}
