// SPDX-License-Identifier: MPL-2.0
using System.Net;
using System.Net.Http.Headers;

namespace SagaEngine.Scripting;

public sealed partial class ScriptSave
{
    internal SaveFiles? TransferFiles => files;
}

internal sealed partial class SaveFiles
{
    // Resolve on the worker, using the same name and symlink checks as Save.ReadBytes.
    internal string TransferPath(string name) =>
        FilePath(name) ?? throw new IOException("Invalid Save file.");

    internal async Task DownloadAsync(string name, Func<Stream, Task> write, CancellationToken token)
    {
        var destination = TransferPath(name);
        Directory.CreateDirectory(FileFolder);
        var temporary = Path.Combine(FileFolder, "." + Guid.NewGuid().ToString("N") + ".tmp");
        try
        {
            await using (var output = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write,
                FileShare.None, 32768, FileOptions.Asynchronous))
            {
                await write(output).ConfigureAwait(false);
                await output.FlushAsync(token).ConfigureAwait(false);
            }
            token.ThrowIfCancellationRequested();
            if (TransferPath(name) != destination) throw new IOException();
            File.Move(temporary, destination, overwrite: true);
        }
        finally
        {
            try { File.Delete(temporary); }
            catch (Exception ex) when (FileError(ex)) { }
        }
    }
}

internal sealed class HttpFileContent : HttpContent
{
    private readonly FileStream source;
    private readonly Action<long> progress;
    private readonly long length;

    internal HttpFileContent(FileStream source, Action<long> progress)
    {
        this.source = source;
        this.progress = progress;
        length = source.Length;
        Headers.ContentType = new MediaTypeHeaderValue("application/octet-stream");
    }

    protected override bool TryComputeLength(out long size) { size = length; return true; }

    protected override Task SerializeToStreamAsync(Stream stream, TransportContext? context) =>
        SerializeToStreamAsync(stream, context, CancellationToken.None);

    protected override async Task SerializeToStreamAsync(Stream stream, TransportContext? context, CancellationToken token)
    {
        byte[] buffer = new byte[32768];
        long sent = 0;
        while (sent < length)
        {
            int size = (int)Math.Min(buffer.Length, length - sent);
            int count = await source.ReadAsync(buffer.AsMemory(0, size), token).ConfigureAwait(false);
            if (count == 0) throw new EndOfStreamException();
            await stream.WriteAsync(buffer.AsMemory(0, count), token).ConfigureAwait(false);
            sent += count;
            progress(sent);
        }
    }
}
