using System.Buffers;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Sunfleck;

/// <summary>Small local debug service used by editor integrations.</summary>
internal sealed class DebugServer : IDisposable
{
    private readonly App app;
    internal string PipeName { get; }
    private readonly NamedPipeServerStream server;
    private readonly string session = $"pipe-{Environment.ProcessId}-{Guid.NewGuid():N}";
    private readonly CancellationTokenSource stopping = new();
    private readonly Task serverTask;

    internal DebugServer(App app, string pipeName)
    {
        this.app = app;
        PipeName = pipeName;
        try
        {
            // Keep ownership between clients and report name conflicts at startup.
            server = new NamedPipeServerStream(pipeName, PipeDirection.InOut, 1,
                PipeTransmissionMode.Byte, PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly | PipeOptions.FirstPipeInstance);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            stopping.Dispose();
            throw new InvalidOperationException($"Cannot open debug Pipe '{pipeName}'. It may already be in use; choose a different SUNFLECK_DEBUG_PIPE for each application.", error);
        }
        serverTask = Task.Run(RunAsync);
    }

    private async Task RunAsync()
    {
        try
        {
            while (!stopping.IsCancellationRequested)
            {
                await server.WaitForConnectionAsync(stopping.Token);
                try { await HandleClientAsync(server, stopping.Token); }
                catch (IOException) { /* A disconnected editor must not stop the listener. */ }
                catch (OperationCanceledException) when (!stopping.IsCancellationRequested) { }
                finally
                {
                    // A client that closed its handle leaves a broken connection;
                    // IsConnected is then false, but Disconnect is still required.
                    if (!stopping.IsCancellationRequested) { server.Disconnect(); }
                }
            }
        }
        catch (OperationCanceledException) when (stopping.IsCancellationRequested)
        {
        }
        catch (IOException) when (stopping.IsCancellationRequested)
        {
        }
        catch (ObjectDisposedException) when (stopping.IsCancellationRequested)
        {
        }
    }

    private async Task HandleClientAsync(Stream stream, CancellationToken cancellationToken)
    {
        using var reader = new StreamReader(stream, Encoding.UTF8, false, 4096, leaveOpen: true);
        while (!cancellationToken.IsCancellationRequested)
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(2));
            var line = await reader.ReadLineAsync(timeout.Token);
            if (line is null) { return; }
            JsonObject response;
            try
            {
                var request = JsonNode.Parse(line)?.AsObject() ?? throw new ArgumentException("Invalid debug request.");
                if (request["method"]?.GetValue<string>() == "snapshot")
                {
                    timeout.CancelAfter(TimeSpan.FromSeconds(12));
                }
                response = await HandleRequestAsync(request, timeout.Token);
            }
            catch (Exception error) when (error is ArgumentException or InvalidOperationException or IOException or JsonException or NotSupportedException or SunfleckException)
            {
                response = new JsonObject { ["error"] = error.Message };
            }
            // Write a single UTF-8 frame. Avoid duplicating a large tree as a UTF-16 string.
            var buffer = new ArrayBufferWriter<byte>();
            using (var writer = new Utf8JsonWriter(buffer))
            {
                response.WriteTo(writer);
            }
            buffer.GetSpan(1)[0] = (byte)'\n';
            buffer.Advance(1);
            var payload = buffer.WrittenMemory;
            const int chunkSize = 65536;
            for (int offset = 0; offset < payload.Length;)
            {
                // Unix domain sockets can buffer several chunks before one write
                // completes. Allow a slow reader to drain that queue, but still
                // retire a stalled connection and service the next client.
                timeout.CancelAfter(TimeSpan.FromSeconds(6));
                int count = Math.Min(chunkSize, payload.Length - offset);
                await stream.WriteAsync(payload.Slice(offset, count), timeout.Token);
                offset += count;
            }
        }
    }

    private async Task<JsonObject> HandleRequestAsync(JsonObject request, CancellationToken cancellationToken)
    {
        string method = request["method"]?.GetValue<string>() ?? throw new ArgumentException("Debug method is required.");
        return method switch
        {
            "hello" => new JsonObject
            {
                ["protocol"] = 1,
                ["session"] = session,
                ["methods"] = new JsonArray("snapshot", "request")
            },
            "snapshot" => new JsonObject { ["result"] = await SnapshotAsync(request, cancellationToken) },
            "request" => new JsonObject { ["result"] = await RequestAsync(request, cancellationToken) },
            _ => throw new NotSupportedException($"Unsupported debug method: {method}")
        };
    }

    private async Task<JsonObject> SnapshotAsync(JsonObject request, CancellationToken cancellationToken)
    {
        ulong detail = ulong.MaxValue;
        if (request["detailObject"] is { } selected &&
            !ulong.TryParse(selected.GetValue<string>(), System.Globalization.NumberStyles.None,
                System.Globalization.CultureInfo.InvariantCulture, out detail))
        {
            throw new ArgumentException("Invalid object identity.");
        }
        string? snapshot = null;
        await app.InvokeAsync(() => snapshot = app.GetDebugTree(detail), cancellationToken);
        var result = JsonNode.Parse(snapshot ?? throw new InvalidOperationException("Debug snapshot is unavailable."))!.AsObject();
        result["debugSession"] = session;
        result["processId"] = Environment.ProcessId;
        result["debugProtocol"] = new JsonObject
        {
            ["version"] = 1,
            ["methods"] = new JsonArray("snapshot", "pick", "cancelPick", "highlight")
        };
        return result;
    }

    private async Task<JsonObject> RequestAsync(JsonObject request, CancellationToken cancellationToken)
    {
        string method = request["request"]?.GetValue<string>() ?? request["command"]?.GetValue<string>() ??
            throw new ArgumentException("Debug request method is required.");
        if (method is not ("pick" or "cancelPick" or "highlight"))
        {
            throw new NotSupportedException($"Unsupported debug request: {method}");
        }
        Result result = Result.Ok;
        ulong objectId = 0;
        if (method == "highlight" && !ulong.TryParse(request["object"]?.GetValue<string>(),
            System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out objectId))
        {
            throw new ArgumentException("Invalid highlight object identity.");
        }
        await app.InvokeAsync(() =>
        {
            try {
                if (method == "highlight") { result = Native.DebugHighlight(app.Handle, objectId, 1000); }
                else { app.SetDebugPicking(method == "pick"); }
            }
            catch (SunfleckException error) { result = error.Result; }
        }, cancellationToken);
        return new JsonObject { ["session"] = session, ["result"] = (int)result, ["method"] = method };
    }

    public void Dispose()
    {
        stopping.Cancel();
        // Release the name immediately, including a listener awaiting a client.
        server.Dispose();
    }
}

public sealed partial class App
{
    [DllImport("sunfleck_native", EntryPoint = "ui_app_enable_debug_server", CallingConvention = CallingConvention.Cdecl)]
    private static extern Result DisableNativeDebugServer(nint app, nint pipe);

    private DebugServer? debugServer;

    /// <summary>Override or disable the local editor service automatically configured by SUNFLECK_DEBUG_PIPE.</summary>
    public void EnableDebugServer(string? pipeName)
    {
        _ = Handle;
        if (!string.IsNullOrWhiteSpace(pipeName))
        {
            if (pipeName.Any(char.IsWhiteSpace) || pipeName.Contains('\\') || pipeName.Contains('/'))
            {
                throw new ArgumentException("The debug pipe name must be a local name without spaces or path separators.", nameof(pipeName));
            }
            if (debugServer?.PipeName == pipeName) { return; }
            var next = new DebugServer(this, pipeName);
            if (OperatingSystem.IsWindows())
            {
                SunfleckException.Check(DisableNativeDebugServer(Handle, 0));
            }
            debugServer?.Dispose();
            debugServer = next;
        }
        else
        {
            if (OperatingSystem.IsWindows())
            {
                SunfleckException.Check(DisableNativeDebugServer(Handle, 0));
            }
            debugServer?.Dispose();
            debugServer = null;
        }
    }
}
