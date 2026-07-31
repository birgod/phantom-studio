using Phantom.Core;

namespace Phantom.Scene3d;

/// <summary>
/// Base for a script that becomes a 3D component.
///
/// Named for the engine module it belongs to, so a script says where it comes
/// from: `using Phantom.Scene3d;`.
/// </summary>
public class PhComponent3d : PhObject
{
    /// <summary>The node this component is attached to.</summary>
    public PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhObject(handle)
            : null;

    // Lifecycle. Overriding is optional -- the host only calls what exists.
    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}
