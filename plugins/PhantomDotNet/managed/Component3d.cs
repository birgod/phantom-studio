namespace PhEngine.Scene3d;

/// <summary>
/// Base for a script that becomes a 3D component.
///
/// Named for the engine module it belongs to, so a script says where it comes
/// from: `using PhEngine.Scene3d;`.
/// </summary>
public class Component3d : PhEngine.Core.PhObject
{
    /// <summary>The node this component is attached to.</summary>
    public PhEngine.Core.PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhEngine.Core.PhObject(handle)
            : null;

    // Lifecycle. Overriding is optional -- the host only calls what exists.
    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}
