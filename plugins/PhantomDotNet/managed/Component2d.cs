namespace PhEngine.Scene2d;

/// <summary>Base for a script that becomes a 2D component.</summary>
public class Component2d : PhEngine.Core.PhObject
{
    public PhEngine.Core.PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhEngine.Core.PhObject(handle)
            : null;

    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}
