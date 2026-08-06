namespace PhantomEngine.SceneGraph;

/// <summary>
/// What an exec pin is declared as: it says *when* to run, not what to run on,
/// so there is no value for the field to hold.
///
/// In SceneGraph, and spelled with the engine's prefix like every other engine
/// type a script names: it is a type, and a type lives in the module it belongs
/// to -- only a graph node has pins. The [Input] / [Output] attributes stay at
/// the root beside [Export], because they are how a script declares itself
/// rather than something it holds.
/// </summary>
public sealed class PhExec
{
}
