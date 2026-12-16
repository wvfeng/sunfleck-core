using System.Runtime.InteropServices;

namespace Sunfleck;

public readonly record struct ResourceLimits(uint PostCapacity, uint HostInputBytes, ulong ModelCapacity);
public readonly record struct ResourceUsage(uint Posts, uint PeakPosts, ulong Models, ulong PeakModels,
    ulong Sources, ulong Commands, ulong RejectedPosts, ulong RejectedModels, ulong ReplacedRefreshes, ulong EvictedDiagnostics);

public sealed partial class App
{
    public ResourceLimits ResourceLimits
    {
        get
        {
            Native.Limits limits = new() { Size = (uint)Marshal.SizeOf<Native.Limits>() };
            SunfleckException.Check(Native.GetResourceLimits(Handle, ref limits));
            return new(limits.PostCapacity, limits.HostInputBytes, limits.ModelCapacity);
        }
        set
        {
            Native.Limits limits = new()
            {
                Size = (uint)Marshal.SizeOf<Native.Limits>(),
                PostCapacity = value.PostCapacity,
                HostInputBytes = value.HostInputBytes,
                ModelCapacity = value.ModelCapacity
            };
            SunfleckException.Check(Native.SetResourceLimits(Handle, in limits));
        }
    }

    public ResourceUsage ResourceUsage
    {
        get
        {
            Native.Usage u = new() { Size = (uint)Marshal.SizeOf<Native.Usage>() };
            SunfleckException.Check(Native.GetResourceUsage(Handle, ref u));
            return new(u.Posts, u.PeakPosts, u.Models, u.PeakModels, u.Sources, u.Commands,
                u.RejectedPosts, u.RejectedModels, u.ReplacedRefreshes, u.EvictedDiagnostics);
        }
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct Limits
    {
        internal uint Size, PostCapacity, HostInputBytes;
        internal ulong ModelCapacity;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Usage
    {
        internal uint Size, Posts, PeakPosts;
        internal ulong Models, PeakModels, Sources, Commands, RejectedPosts, RejectedModels, ReplacedRefreshes, EvictedDiagnostics;
    }

    [DllImport(Library, EntryPoint = "ui_app_get_resource_limits", ExactSpelling = true, CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetResourceLimits(nint app, ref Limits limits);

    [DllImport(Library, EntryPoint = "ui_app_set_resource_limits", ExactSpelling = true, CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetResourceLimits(nint app, in Limits limits);

    [DllImport(Library, EntryPoint = "ui_app_get_resource_usage", ExactSpelling = true, CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetResourceUsage(nint app, ref Usage usage);
}
