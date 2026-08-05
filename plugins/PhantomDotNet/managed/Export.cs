namespace PhantomEngine;

/// <summary>
/// Marks a field or property the editor should show and serialize, the way
/// Godot's [Export] and Unity's [SerializeField] do.
///
/// Opt-in rather than "every public field": a script has plenty of state that
/// is nobody's business but its own.
///
/// At the root rather than in a module namespace: unlike the types beside it,
/// this is not a reflected engine type but part of how a script declares
/// itself, and it means the same thing whichever module the class belongs to.
/// </summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class ExportAttribute : Attribute
{
    /// <summary>Smallest value the editor will offer. Unset leaves it open.</summary>
    public double Min { get; set; } = double.NaN;

    /// <summary>Largest value the editor will offer.</summary>
    public double Max { get; set; } = double.NaN;

    /// <summary>How much one nudge of the field changes the value.</summary>
    public double Step { get; set; } = double.NaN;

    /// <summary>Digits shown after the point.</summary>
    public int Decimals { get; set; } = -1;

    /// <summary>
    /// Which editor to use where a type allows more than one -- "slider" for a
    /// bounded number, "path" for a file. The same names a native property
    /// declares, because they mean the same thing to the same panel.
    /// </summary>
    public string? Widget { get; set; }
}

/// <summary>
/// Marks a field as an input pin on a class the graph evaluates.
///
/// The member is an ordinary one: what arrived on the pin is put on the object
/// before Process() runs, so the class reads it like anything else. An
/// unconnected pin leaves whatever the field was declared as.
///
/// A pin is not an [Export]: an export is the object's own state and is saved
/// with the scene, a pin is where a value passes through on its way somewhere
/// else and is not saved at all.
/// </summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class InputAttribute : Attribute
{
    /// <summary>
    /// The graph's word for what flows through ("number", "image", ...).
    /// Unset derives it from the declared type, which is the normal case.
    /// </summary>
    public string? Type { get; set; }
}

/// <summary>
/// Marks a field as an output pin. What Process() left on it is put on the pin
/// when Process() returns. See <see cref="InputAttribute"/>.
/// </summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class OutputAttribute : Attribute
{
    /// <summary>The graph's word for what flows through. Unset derives it.</summary>
    public string? Type { get; set; }
}

/// <summary>
/// What an exec pin is declared as: it says *when* to run, not what to run on,
/// so there is no value for the field to hold.
/// </summary>
public sealed class Exec
{
}
