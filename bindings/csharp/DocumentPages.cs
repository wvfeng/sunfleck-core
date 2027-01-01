using Microsoft.Win32.SafeHandles;
using System.Runtime.InteropServices;

namespace Sunfleck;

/// <summary>Paper dimensions and margins in integer DIPs. Output resolution ranges from 96 to 600 DPI.</summary>
public sealed record DocumentPageSettings(int Width = 794, int Height = 1123,
    int MarginLeft = 48, int MarginTop = 48, int MarginRight = 48, int MarginBottom = 48, int Dpi = 96);

public sealed partial class Node
{
    /// <summary>Capture the complete document without scrolling or changing its selection.</summary>
    public DocumentPages PaginateDocument(DocumentPageSettings? settings = null)
    {
        settings ??= new();
        if (settings.Width <= 0 || settings.Height <= 0 || settings.MarginLeft < 0 || settings.MarginTop < 0 ||
            settings.MarginRight < 0 || settings.MarginBottom < 0 || settings.Dpi < 0)
        {
            throw new SunfleckException(Result.InvalidArgument);
        }
        var options = new Native.PageSettings
        {
            Size = (uint)Marshal.SizeOf<Native.PageSettings>(), Version = 1,
            Width = (uint)settings.Width, Height = (uint)settings.Height,
            Left = (uint)settings.MarginLeft, Top = (uint)settings.MarginTop,
            Right = (uint)settings.MarginRight, Bottom = (uint)settings.MarginBottom, Dpi = (uint)settings.Dpi
        };
        var result = Native.DocumentPaginate(Handle, in options, out var handle);
        try
        {
            SunfleckException.Check(result);
            return new DocumentPages(handle);
        }
        catch
        {
            handle?.Dispose();
            throw;
        }
    }
}

/// <summary>Independent document snapshot. Read, render and print on the creating thread.</summary>
public sealed class DocumentPages : IDisposable
{
    private readonly DocumentPagesHandle handle;
    private readonly int thread = Environment.CurrentManagedThreadId;
    private readonly int count, width, height;

    internal DocumentPages(DocumentPagesHandle handle)
    {
        this.handle = handle;
        SunfleckException.Check(Native.DocumentPagesInfo(handle, out var pages, out var w, out var h));
        count = checked((int)pages);
        width = checked((int)w);
        height = checked((int)h);
    }

    public int Count { get { CheckAccess(); return count; } }
    /// <summary>Page width in output pixels, including margins.</summary>
    public int Width { get { CheckAccess(); return width; } }
    /// <summary>Page height in output pixels, including margins.</summary>
    public int Height { get { CheckAccess(); return height; } }

    private void CheckAccess()
    {
        ObjectDisposedException.ThrowIf(handle.IsClosed, this);
        if (Environment.CurrentManagedThreadId != thread) { throw new SunfleckException(Result.WrongThread); }
    }

    private void CheckRange(int start, int length)
    {
        CheckAccess();
        if (start < 0 || length <= 0 || start >= count || length > count - start)
        {
            throw new SunfleckException(Result.InvalidArgument);
        }
    }

    /// <summary>Render a zero-based page to tightly packed, top-down RGBA pixels.</summary>
    public byte[] Render(int index)
    {
        CheckRange(index, 1);
        var pixels = new byte[checked(width * height * 4)];
        RenderCore(index, pixels);
        return pixels;
    }

    /// <summary>Render a page into a buffer of at least Width × Height × 4 bytes.</summary>
    public void Render(int index, Span<byte> pixels)
    {
        CheckRange(index, 1);
        RenderCore(index, pixels);
    }

    private unsafe void RenderCore(int index, Span<byte> pixels)
    {
        fixed (byte* buffer = pixels)
        {
            SunfleckException.Check(Native.DocumentPagesRender(handle, (uint)index, buffer, (nuint)pixels.Length));
        }
    }

    /// <summary>Print all pages synchronously to a named Windows queue.</summary>
    public void Print(string printer, string title, string? outputPath = null)
        => PrintRange(0, count, printer, title, outputPath);

    /// <summary>Print consecutive pages from a zero-based index. File output requires an absolute new path.</summary>
    public void PrintRange(int start, int count, string printer, string title, string? outputPath = null)
    {
        CheckRange(start, count);
        SunfleckException.Check(Native.DocumentPagesPrint(handle, App.Utf8(printer), App.Utf8(title),
            outputPath is null ? null : App.Utf8(outputPath), (uint)start, (uint)count));
    }

    public void Dispose() => handle.Dispose();
}

internal sealed class DocumentPagesHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public DocumentPagesHandle() : base(ownsHandle: true) { }

    protected override bool ReleaseHandle()
    {
        Native.DocumentPagesDestroy(handle);
        return true;
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct PageSettings
    {
        internal uint Size, Version, Width, Height, Left, Top, Right, Bottom, Dpi;
    }

    [DllImport(Library, EntryPoint = "ui_document_paginate", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DocumentPaginate(nint node, in PageSettings settings, out DocumentPagesHandle pages);
    [DllImport(Library, EntryPoint = "ui_document_pages_destroy", CallingConvention = CallingConvention.Cdecl)]
    internal static extern void DocumentPagesDestroy(nint pages);
    [DllImport(Library, EntryPoint = "ui_document_pages_info", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DocumentPagesInfo(DocumentPagesHandle pages, out uint count, out uint width, out uint height);
    [DllImport(Library, EntryPoint = "ui_document_pages_render", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DocumentPagesRender(DocumentPagesHandle pages, uint index, byte* buffer, nuint capacity);
    [DllImport(Library, EntryPoint = "ui_document_pages_print", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result DocumentPagesPrint(DocumentPagesHandle pages,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string printer, [MarshalAs(UnmanagedType.LPUTF8Str)] string title,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? outputPath, uint start, uint count);
}
