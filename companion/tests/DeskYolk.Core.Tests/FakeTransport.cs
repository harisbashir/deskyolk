using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Threading.Channels;
using DeskYolk.Core;

namespace DeskYolk.Core.Tests;

/// <summary>An in-memory board link: tests push board messages and read what the companion sent.</summary>
sealed class FakeTransport : ITransport
{
    readonly Channel<TransportMessage> _incoming = Channel.CreateUnbounded<TransportMessage>();
    public List<string> SentText { get; } = new();
    public List<byte[]> SentBinary { get; } = new();
    public bool FailConnect { get; init; }
    public bool SupportsBinary { get; init; } = true;
    public bool Connected { get; private set; }
    public bool Disposed { get; private set; }
    public event Action<string>? TextSent;
    public event Action<byte[]>? BinarySent;

    bool ITransport.SupportsBinary => SupportsBinary;

    public Task ConnectAsync(CancellationToken ct)
    {
        if (FailConnect) throw new IOException("no route to board");
        Connected = true;
        return Task.CompletedTask;
    }

    public Task SendTextAsync(string json)
    {
        lock (SentText) SentText.Add(json);
        TextSent?.Invoke(json);
        return Task.CompletedTask;
    }

    public Task SendBinaryAsync(byte[] frame)
    {
        lock (SentBinary) SentBinary.Add(frame);
        BinarySent?.Invoke(frame);
        return Task.CompletedTask;
    }

    public async IAsyncEnumerable<TransportMessage> ReadAsync([EnumeratorCancellation] CancellationToken ct)
    {
        await foreach (var m in _incoming.Reader.ReadAllAsync(ct)) yield return m;
    }

    public void Board(string json) => _incoming.Writer.TryWrite(new TransportMessage(json, null));
    public void Drop() => _incoming.Writer.TryComplete(new IOException("link dropped"));

    public string[] SentTypes()
    {
        lock (SentText) return SentText.Select(s => JsonDocument.Parse(s).RootElement.GetProperty("t").GetString()!).ToArray();
    }

    public JsonElement LastSent(string type)
    {
        lock (SentText)
            return SentText.Select(s => JsonDocument.Parse(s).RootElement)
                .Last(e => e.GetProperty("t").GetString() == type);
    }

    public List<JsonElement> AllSent(string type)
    {
        lock (SentText)
            return SentText.Select(s => JsonDocument.Parse(s).RootElement)
                .Where(e => e.GetProperty("t").GetString() == type).ToList();
    }

    public ValueTask DisposeAsync()
    {
        Disposed = true;
        _incoming.Writer.TryComplete();
        return ValueTask.CompletedTask;
    }
}

sealed class MemoryKeyStore : IKeyStore
{
    public byte[]? Key { get; set; }
    public byte[]? Load() => Key;
    public void Save(byte[] key) => Key = key;
    public void Clear() => Key = null;
}

static class Wait
{
    public static async Task Until(Func<bool> cond, string what, int ms = 3000)
    {
        var until = DateTime.UtcNow.AddMilliseconds(ms);
        while (!cond())
        {
            if (DateTime.UtcNow > until) throw new TimeoutException($"timed out waiting for {what}");
            await Task.Delay(5);
        }
    }
}
