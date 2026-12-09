#pragma once
#include "ECS/Component.h"
#include "ECS/ComponentDetail.h"
#include "Math/Matrix4.h"
#include "Math/Vector2.h"
#include "Math/Vector3.h"

#include <cstdint>

// Shows its entity's UIDocument on the entity's mesh instead of over the screen: a laptop's
// screen, a menu on a monitor, a sign. RmlUiCore gives each shown surface its own RmlUi context
// and target at Resolution, renders the document into it and puts that image in the mesh
// material's Diffuse and/or Emissive slots. Hiding the document closes it, frees the target and
// puts the material's own textures back, so a surface costs nothing while its page is hidden.
//
// The page sits on one face of the mesh's local box (Face), mapped through the material's
// Tiling and Offset the way its texture is: a primitive Cube shows it on that face, and any mesh
// whose face spans -1..1 in local space and whose UVs follow the Cube's does the same.
//
// Interactive surfaces take the input while their page is shown: the mouse through a ray from
// the main camera onto the face (hover, clicks and the wheel land where the cursor points), and
// the keys, the gamepad and InjectUiNav as the screen's documents would. Script view models
// (RmlUiCore::Model*) bind into a surface's context like the screen's, by name.
class UISurface final
    : public Component<UISurface>
{
    friend class RmlUiCore;

public:
    // The side of the local -1..1 box the page faces.
    enum class SurfaceFace : uint8_t
    {
        PositiveX = 0,
        NegativeX,
        PositiveY,
        NegativeY,
        PositiveZ,
        NegativeZ,
        Count
    };

    UISurface();

    virtual void Init() final;

    virtual void OnSerialize( json& outJson ) final;
    virtual void OnDeserialize( const json& inJson ) final;

#if USING( ME_EDITOR )
    virtual void OnEditorInspect() final;
#endif

    // The page's size in pixels: its layout size (at DpRatio 1 a 16px font is 16 of them) and the
    // target's. Match the face's aspect, or the page stretches.
    Vector2 Resolution = Vector2( 1280.f, 800.f );
    SurfaceFace Face = SurfaceFace::NegativeZ;
    // The page's dp scale, times the player's UI text scale: above 1 makes text and dp-sized
    // boxes bigger on a small or far screen.
    float DpRatio = 1.f;
    // What shows behind the page (opaque): a page drawn over nothing would be see-through.
    Vector3 ClearColor = Vector3( 0.f, 0.f, 0.f );
    // Takes the mouse, keys and navigation while the page is shown.
    bool Interactive = true;
    // Which of the material's slots show the page.
    bool ShowOnDiffuse = true;
    bool ShowOnEmissive = true;

    // The face's frame in local space: its centre (on the box's -1..1 surface), outward normal
    // and the directions the page's x (u) and y (v, before the material's tiling) grow in.
    struct FaceFrame
    {
        Vector3 Center;
        Vector3 Normal;
        Vector3 Tangent;
        Vector3 Bitangent;
    };
    static FaceFrame GetFaceFrame( SurfaceFace InFace );

    // The pixel of the page a world-space ray hits, through the face of a box placed by
    // InLocalToWorld and the material's Tiling and Offset. False when the ray misses the face,
    // runs along it, starts in front of nothing (the face is behind it) or comes from behind
    // the face. OutDistance: along the ray, in world units.
    static bool RayToPixel( const Matrix4& InLocalToWorld, SurfaceFace InFace, const Vector2& InTiling, const Vector2& InOffset,
        const Vector2& InResolution, const Vector3& InOrigin, const Vector3& InDirection, Vector2& OutPixel, float* OutDistance = nullptr );

    // The face in world space, for framing a camera on it: its centre, outward normal, the
    // directions to the page's right and top edges (unit), and its half width and height.
    // False without a Transform.
    struct WorldRect
    {
        Vector3 Center;
        Vector3 Normal;
        Vector3 Right;
        Vector3 Up;
        float HalfWidth = 0.f;
        float HalfHeight = 0.f;
    };
    bool GetWorldRect( WorldRect& OutRect );

    // The page is up on the mesh this frame (its document is shown and its target exists).
    bool IsShowing() const { return m_showing; }

private:
    bool m_showing = false;
};

ME_REGISTER_COMPONENT_FOLDER( UISurface, "UI" )
