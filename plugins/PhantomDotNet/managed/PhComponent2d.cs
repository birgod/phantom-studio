using Phantom.Core;

namespace Phantom.Scene2d;

/// <summary>Base for a script that becomes a 2D component.</summary>
public class PhComponent2d : PhObject
{
    public PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhObject(handle)
            : null;

    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}
