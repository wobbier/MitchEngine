using System;

namespace ScriptCore;

// Inspector layout attributes, honored by Inspector.DrawDefault. [HideInInspector] and
// [FormerName] live in their own files; [AssetFilter] narrows an AssetRef row's browser filter.
// [Unit], [LogRange] and [Widget] give a number the unit field the C++ inspector's numbers have.

/// <summary>
/// Draws the field as a slider clamped to [Min, Max] (float and int fields).
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class RangeAttribute : Attribute
{
    /// <summary>The slider's minimum.</summary>
    public readonly float Min;
    /// <summary>The slider's maximum.</summary>
    public readonly float Max;
    /// <summary>A slider from min to max.</summary>
    public RangeAttribute(float min, float max) { Min = min; Max = max; }
}

/// <summary>
/// What a number means. The inspector shows, types and scrubs a [Unit] field in its unit; the
/// stored value is what the script reads, converted only where a unit says so (Radians,
/// LinearGain, Percent and PitchRatio store one thing and show another). The values match the
/// engine's Reflection::Unit and are only ever added to.
/// </summary>
public enum Unit : byte
{
    /// <summary>A plain number.</summary>
    None = 0,
    /// <summary>Metres (typed as mm, cm, m or km).</summary>
    Meters,
    /// <summary>Millimetres (sensor sizes, focal lengths).</summary>
    Millimeters,
    /// <summary>Degrees.</summary>
    Degrees,
    /// <summary>Stored in radians, shown in degrees.</summary>
    Radians,
    /// <summary>Colour temperature in kelvin.</summary>
    Kelvin,
    /// <summary>Decibels.</summary>
    Decibels,
    /// <summary>Stored as a linear amplitude (1 is 0 dB), shown in decibels.</summary>
    LinearGain,
    /// <summary>Kilograms.</summary>
    Kilograms,
    /// <summary>Newtons.</summary>
    Newtons,
    /// <summary>Exposure value, in stops.</summary>
    EV,
    /// <summary>Seconds.</summary>
    Seconds,
    /// <summary>Milliseconds.</summary>
    Milliseconds,
    /// <summary>Hours.</summary>
    Hours,
    /// <summary>Hertz.</summary>
    Hertz,
    /// <summary>Stored 0..1, shown 0..100 %.</summary>
    Percent,
    /// <summary>A multiplier, shown with an x.</summary>
    Multiplier,
    /// <summary>Metres per second.</summary>
    MetersPerSecond,
    /// <summary>Metres per second squared.</summary>
    MetersPerSecondSq,
    /// <summary>Degrees per second.</summary>
    DegreesPerSecond,
    /// <summary>Pixels.</summary>
    Pixels,
    /// <summary>An aperture, shown as f/N.</summary>
    FStop,
    /// <summary>Stored as a playback-rate ratio, shown in semitones.</summary>
    PitchRatio,
    /// <summary>Frames.</summary>
    Frames,
    /// <summary>Texels.</summary>
    Texels,
    /// <summary>Per metre (densities, fog extinction).</summary>
    PerMeter,
}

/// <summary>
/// The widget a number field asks for with [Widget]. The values match the engine's
/// Reflection::WidgetKind and are only ever added to.
/// </summary>
public enum WidgetKind : byte
{
    /// <summary>The inspector picks: the unit field for a [Unit] or [LogRange] field, a slider for a [Range] alone, else a drag box.</summary>
    Auto = 0,
    /// <summary>The unit field: scrub the label or the value, type a value with units, see the range as a fill bar.</summary>
    Scrub,
    /// <summary>A classic slider over the field's [Range] (or [LogRange]).</summary>
    Slider,
}

/// <summary>
/// Says what a float, double or int field means, e.g. [Unit(Unit.Meters)]: the inspector draws
/// it as a unit field that shows "2.5 m", takes typed values with units ("250 cm") and scrubs
/// from its label.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class UnitAttribute : Attribute
{
    /// <summary>The field's unit.</summary>
    public readonly Unit Unit;
    /// <summary>The field is a number in this unit.</summary>
    public UnitAttribute(Unit unit) { Unit = unit; }
}

/// <summary>
/// Draws a float, double or int field as a unit field that scrubs and fills in log space from
/// Min to Max (Min at least 0), for values that span orders of magnitude. Alone, the range also
/// clamps the value; with a [Range] on the same field, [Range] clamps and this is only the span
/// a scrub and the fill bar cover.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class LogRangeAttribute : Attribute
{
    /// <summary>Where the log scale starts (0 or more).</summary>
    public readonly float Min;
    /// <summary>Where the log scale ends.</summary>
    public readonly float Max;
    /// <summary>A log scale from min to max.</summary>
    public LogRangeAttribute(float min, float max) { Min = min; Max = max; }
}

/// <summary>
/// Picks the widget a float, double or int field is drawn with, e.g. [Widget(WidgetKind.Scrub)]
/// for a unit field on a plain number, or [Widget(WidgetKind.Slider)] to keep a slider on a
/// field with a [Unit].
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class WidgetAttribute : Attribute
{
    /// <summary>The widget asked for.</summary>
    public readonly WidgetKind Kind;
    /// <summary>The field is drawn with this widget.</summary>
    public WidgetAttribute(WidgetKind kind) { Kind = kind; }
}

/// <summary>
/// Hover text on the field's row.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class TooltipAttribute : Attribute
{
    /// <summary>The hover text.</summary>
    public readonly string Text;
    /// <summary>Hover text for the field.</summary>
    public TooltipAttribute(string text) { Text = text; }
}

/// <summary>
/// A section heading drawn above the field.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class HeaderAttribute : Attribute
{
    /// <summary>The heading.</summary>
    public readonly string Text;
    /// <summary>A heading above the field.</summary>
    public HeaderAttribute(string text) { Text = text; }
}

/// <summary>
/// Vertical spacing above the field (defaults to half a line).
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class SpaceAttribute : Attribute
{
    /// <summary>The gap in pixels (0: half a line).</summary>
    public readonly float Height;
    /// <summary>Space above the field (0: half a line).</summary>
    public SpaceAttribute(float height = 0f) { Height = height; }
}

/// <summary>
/// Draws a string field as a multi-line text box.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class MultilineAttribute : Attribute
{
    /// <summary>The text box's height in lines.</summary>
    public readonly int Lines;
    /// <summary>A text box this many lines high.</summary>
    public MultilineAttribute(int lines = 4) { Lines = lines; }
}

/// <summary>
/// Shown greyed out; the value can't be edited in the inspector (it still saves and loads).
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class ReadOnlyAttribute : Attribute { }

/// <summary>
/// Limits an AssetRef row to an asset type, e.g. [AssetFilter("Texture")] or a file extension.
/// </summary>
[AttributeUsage(AttributeTargets.Field)]
public sealed class AssetFilterAttribute : Attribute
{
    /// <summary>The asset type or file extension.</summary>
    public readonly string Filter;
    /// <summary>Limits the field's asset picker to a type ("Texture") or an extension.</summary>
    public AssetFilterAttribute(string filter) { Filter = filter; }
}
