using System;
using System.Reflection;
using ScriptCore;
using Xunit;

// ME-341: [Unit], [LogRange] and [Widget] reach the editor's number row. The enums cross to the
// engine by value (Reflection::Unit and WidgetKind in Reflection.h, pinned to the same numbers
// by static_asserts in ImGui.bindings.cpp), and Inspector.cs's NumberRow turns a field's
// attributes into what ImGui_Number takes.
public class InspectorAttributeTests
{
    private sealed class Probe
    {
        [Unit(Unit.Meters)] public float Reach;
        [LogRange(0.1f, 1000f)] public float Cutoff;
        [Range(0f, 20000f)] [LogRange(20f, 2000f)] [Unit(Unit.Hertz)] public float Band;
        [Range(0f, 10f)] [Unit(Unit.Seconds)] [Widget(WidgetKind.Slider)] public float Fade;
        [Widget(WidgetKind.Scrub)] public int Count;
        [Range(0f, 10f)] public float Plain;
        public float Bare;
    }

    [Fact]
    public void Units_and_widget_kinds_keep_the_engines_values()
    {
        string[] units =
        {
            "None", "Meters", "Millimeters", "Degrees", "Radians", "Kelvin", "Decibels", "LinearGain", "Kilograms",
            "Newtons", "EV", "Seconds", "Milliseconds", "Hours", "Hertz", "Percent", "Multiplier", "MetersPerSecond",
            "MetersPerSecondSq", "DegreesPerSecond", "Pixels", "FStop", "PitchRatio", "Frames", "Texels", "PerMeter",
        };
        Assert.Equal(units, Enum.GetNames<Unit>());
        for (int i = 0; i < units.Length; ++i)
        {
            Assert.Equal(i, (int)Enum.Parse<Unit>(units[i]));
        }
        Assert.Equal(new[] { "Auto", "Scrub", "Slider" }, Enum.GetNames<WidgetKind>());
        Assert.Equal(0, (int)WidgetKind.Auto);
        Assert.Equal(1, (int)WidgetKind.Scrub);
        Assert.Equal(2, (int)WidgetKind.Slider);
    }

    [Fact]
    public void Attributes_hold_what_they_were_given()
    {
        Assert.Equal(Unit.Decibels, new UnitAttribute(Unit.Decibels).Unit);
        var log = new LogRangeAttribute(0.5f, 50f);
        Assert.Equal(0.5f, log.Min);
        Assert.Equal(50f, log.Max);
        Assert.Equal(WidgetKind.Slider, new WidgetAttribute(WidgetKind.Slider).Kind);
    }

    // NumberRow is internal to ScriptCore: read through reflection.
    private static bool TryRow(string field, out object row)
    {
        Type type = typeof(Script).Assembly.GetType("ScriptCore.NumberRow", true);
        object[] arguments = { typeof(Probe).GetField(field), null };
        bool found = (bool)type.GetMethod("TryFrom", BindingFlags.Public | BindingFlags.Static).Invoke(null, arguments);
        row = arguments[1];
        return found;
    }

    private static T Get<T>(object row, string name) => (T)row.GetType().GetField(name).GetValue(row);

    private const int HasRange = 1, HasSoftRange = 2, Log = 4;

    [Fact]
    public void A_unit_alone_is_an_unbounded_unit_field()
    {
        Assert.True(TryRow("Reach", out object row));
        Assert.Equal(Unit.Meters, Get<Unit>(row, "Unit"));
        Assert.Equal(WidgetKind.Auto, Get<WidgetKind>(row, "Widget"));
        Assert.Equal(0, Get<int>(row, "Flags"));
    }

    [Fact]
    public void A_log_range_alone_is_the_hard_range()
    {
        Assert.True(TryRow("Cutoff", out object row));
        Assert.Equal(Unit.None, Get<Unit>(row, "Unit"));
        Assert.Equal(HasRange | Log, Get<int>(row, "Flags"));
        Assert.Equal(0.1f, Get<float>(row, "Min"));
        Assert.Equal(1000f, Get<float>(row, "Max"));
    }

    [Fact]
    public void A_log_range_beside_a_range_is_the_soft_span()
    {
        Assert.True(TryRow("Band", out object row));
        Assert.Equal(Unit.Hertz, Get<Unit>(row, "Unit"));
        Assert.Equal(HasRange | HasSoftRange | Log, Get<int>(row, "Flags"));
        Assert.Equal(0f, Get<float>(row, "Min"));
        Assert.Equal(20000f, Get<float>(row, "Max"));
        Assert.Equal(20f, Get<float>(row, "SoftMin"));
        Assert.Equal(2000f, Get<float>(row, "SoftMax"));
    }

    [Fact]
    public void A_widget_choice_travels_with_the_range()
    {
        Assert.True(TryRow("Fade", out object fade));
        Assert.Equal(WidgetKind.Slider, Get<WidgetKind>(fade, "Widget"));
        Assert.Equal(Unit.Seconds, Get<Unit>(fade, "Unit"));
        Assert.Equal(HasRange, Get<int>(fade, "Flags"));
        Assert.Equal(10f, Get<float>(fade, "Max"));

        Assert.True(TryRow("Count", out object count));
        Assert.Equal(WidgetKind.Scrub, Get<WidgetKind>(count, "Widget"));
        Assert.Equal(0, Get<int>(count, "Flags"));
    }

    [Fact]
    public void Fields_without_the_attributes_keep_their_plain_rows()
    {
        Assert.False(TryRow("Plain", out _));
        Assert.False(TryRow("Bare", out _));
    }
}
