using DeskYolk.Protocol;

namespace DeskYolk.Core.Bambu;

/// <summary>
/// What the client needs to reach the account's printers. Region is "global" or "china"; an empty token
/// means signed out. Serials are the printers to watch.
/// </summary>
public sealed record BambuLogin(string Uid, string AccessToken, IReadOnlyList<string> Serials, string Region);

public enum MqttConnectResult { Ok, AuthFailed, Failed }

/// <summary>One MQTT session over TLS to Bambu's broker; a new one is made for every attempt.</summary>
public interface IBambuMqtt : IAsyncDisposable
{
    /// <summary>A message arrived: its topic and payload.</summary>
    event Action<string, string>? Message;
    /// <summary>Raised when an established session drops.</summary>
    event Action? Disconnected;
    Task<MqttConnectResult> ConnectAsync(string host, string username, string password, CancellationToken ct);
    Task SubscribeAsync(string topic, CancellationToken ct);
    Task PublishAsync(string topic, string payload, CancellationToken ct);
}

public interface IBambuSource
{
    /// <summary>The printer's status; <see cref="BambuStatus.NotSetUp"/> for a serial that isn't watched.</summary>
    BambuStatus Status(string serial);
    /// <summary>A watched printer's status changed: its serial and the new status.</summary>
    event Action<string, BambuStatus>? Changed;
}

/// <summary>
/// Watches the account's Bambu printers through Bambu's cloud broker (read-only), on one session: asks each
/// for a full report on connect and whenever it goes quiet, and calls a printer off when it doesn't answer.
/// </summary>
public sealed class BambuClient : IBambuSource
{
    static readonly TimeSpan RetryMin = TimeSpan.FromSeconds(10);
    static readonly TimeSpan RetryMax = TimeSpan.FromMinutes(10);  // dead tokens and repeated drops back off to this
    static readonly TimeSpan Quiet = TimeSpan.FromSeconds(330);     // no report this long: ask for a full one
    static readonly TimeSpan PushallEvery = TimeSpan.FromMinutes(5);  // Bambu's limit on full reports
    static readonly TimeSpan Answer = TimeSpan.FromSeconds(30);     // full report unanswered this long: printer is off
    static readonly TimeSpan Tick = TimeSpan.FromSeconds(1);
    const string Pushall = """{"pushing":{"sequence_id":"0","command":"pushall"}}""";

    sealed class Printer
    {
        public readonly BambuModel Model = new();
        public BambuStatus Current = BambuStatus.NotSetUp;
        public DateTimeOffset? LastReport;
    }

    readonly Func<IBambuMqtt> _mqtt;
    readonly Func<BambuLogin?> _login;
    readonly TimeProvider _time;
    readonly object _lock = new();
    readonly Dictionary<string, Printer> _printers = new(StringComparer.Ordinal);
    TaskCompletionSource _wake = new(TaskCreationOptions.RunContinuationsAsynchronously);

    public BambuClient(Func<IBambuMqtt> mqtt, Func<BambuLogin?> login, TimeProvider time)
    {
        _mqtt = mqtt;
        _login = login;
        _time = time;
    }

    public event Action<string, BambuStatus>? Changed;

    public BambuStatus Status(string serial)
    {
        lock (_lock) return _printers.TryGetValue(serial, out var p) ? p.Current : BambuStatus.NotSetUp;
    }

    /// <summary>Call after sign-in, sign-out, a token refresh or a change to the printers.</summary>
    public void Reconfigure()
    {
        lock (_lock) _wake.TrySetResult();
    }

    public async Task RunAsync(CancellationToken ct)
    {
        var retry = RetryMin;
        try
        {
            while (!ct.IsCancellationRequested)
            {
                TakeWake();
                var login = _login();
                var serials = Watch(login);
                if (login is null || serials.Count == 0)
                {
                    await WaitAsync(Timeout.InfiniteTimeSpan, null, ct).ConfigureAwait(false);
                    continue;
                }
                if (string.IsNullOrEmpty(login.AccessToken))
                {
                    // Printers are picked but Bambu signed us out: say so until there is a token again.
                    UpdateAll(m => { m.SetOffline(); m.SetTokenExpired(true); });
                    await WaitAsync(Timeout.InfiniteTimeSpan, null, ct).ConfigureAwait(false);
                    continue;
                }
                UpdateAll(m => { if (m.Status.Phase == BambuPhase.NotSetUp) m.SetOffline(); });

                var result = await SessionAsync(login, serials, ct).ConfigureAwait(false);
                if (result == Outcome.Reconfigured) { retry = RetryMin; continue; }
                if (result == Outcome.AuthFailed)
                {
                    UpdateAll(m => { m.SetOffline(); m.SetTokenExpired(true); });
                    await WaitAsync(RetryMax, null, ct).ConfigureAwait(false);
                    continue;
                }
                if (result == Outcome.Dropped) retry = RetryMin;  // it was up: start the backoff over
                UpdateAll(m => { var expired = m.Status.TokenExpired; m.SetOffline(); m.SetTokenExpired(expired); });
                await WaitAsync(retry, null, ct).ConfigureAwait(false);
                retry = retry * 2 > RetryMax ? RetryMax : retry * 2;
            }
        }
        catch (OperationCanceledException) { }
    }

    /// <summary>Makes the watched set match the login's serials; dropped printers go back to not set up.</summary>
    List<string> Watch(BambuLogin? login)
    {
        var serials = (login?.Serials ?? []).Where(s => !string.IsNullOrWhiteSpace(s)).Distinct(StringComparer.Ordinal).ToList();
        List<string> dropped;
        lock (_lock)
        {
            dropped = _printers.Keys.Where(k => !serials.Contains(k)).ToList();
            foreach (var k in dropped) _printers.Remove(k);
            foreach (var k in serials) _printers.TryAdd(k, new Printer());
        }
        foreach (var k in dropped) Changed?.Invoke(k, BambuStatus.NotSetUp);
        return serials;
    }

    enum Outcome { Failed, AuthFailed, Dropped, Reconfigured }

    async Task<Outcome> SessionAsync(BambuLogin login, List<string> serials, CancellationToken ct)
    {
        var dropped = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var mqtt = _mqtt();
        mqtt.Message += OnMessage;
        mqtt.Disconnected += () => dropped.TrySetResult();
        try
        {
            MqttConnectResult r;
            try { r = await mqtt.ConnectAsync(Host(login.Region), "u_" + login.Uid, login.AccessToken, ct).ConfigureAwait(false); }
            catch (Exception e) when (e is not OperationCanceledException) { r = MqttConnectResult.Failed; }
            if (r == MqttConnectResult.AuthFailed) return Outcome.AuthFailed;
            if (r != MqttConnectResult.Ok) return Outcome.Failed;

            lock (_lock)
                foreach (var p in _printers.Values) p.LastReport = null;
            UpdateAll(m => m.SetTokenExpired(false));
            var start = _time.GetUtcNow();
            var lastPushall = serials.ToDictionary(s => s, _ => start);
            var awaiting = serials.ToDictionary(s => s, _ => (DateTimeOffset?)start);  // full reports we're waiting on
            foreach (var serial in serials)
                await mqtt.SubscribeAsync($"device/{serial}/report", ct).ConfigureAwait(false);
            foreach (var serial in serials)
                await mqtt.PublishAsync($"device/{serial}/request", Pushall, ct).ConfigureAwait(false);

            while (true)
            {
                if (await WaitAsync(Tick, dropped.Task, ct).ConfigureAwait(false) is { } woke)
                    return woke == dropped.Task ? Outcome.Dropped : Outcome.Reconfigured;
                var now = _time.GetUtcNow();
                foreach (var serial in serials)
                {
                    DateTimeOffset? last;
                    lock (_lock) last = _printers.TryGetValue(serial, out var p) ? p.LastReport : null;
                    if (awaiting[serial] is { } a && last >= a) awaiting[serial] = null;
                    if (awaiting[serial] is { } w && now - w >= Answer)
                    {
                        awaiting[serial] = null;
                        Update(serial, m => m.SetOffline());  // the broker is up but the printer didn't answer
                    }
                    if ((last is null || now - last >= Quiet) && now - lastPushall[serial] >= PushallEvery)
                    {
                        lastPushall[serial] = now;
                        awaiting[serial] ??= now;
                        await mqtt.PublishAsync($"device/{serial}/request", Pushall, ct).ConfigureAwait(false);
                    }
                }
            }
        }
        catch (Exception e) when (e is not OperationCanceledException) { return Outcome.Dropped; }
        finally
        {
            mqtt.Message -= OnMessage;
            try { await mqtt.DisposeAsync().ConfigureAwait(false); } catch (Exception) { }
        }
    }

    static string Host(string region) =>
        string.Equals(region, "china", StringComparison.OrdinalIgnoreCase) ? "cn.mqtt.bambulab.com" : "us.mqtt.bambulab.com";

    /// <summary>"device/{serial}/report" → the serial, or null.</summary>
    static string? SerialOf(string topic)
    {
        var parts = topic.Split('/');
        return parts is ["device", { Length: > 0 } serial, "report"] ? serial : null;
    }

    void OnMessage(string topic, string json)
    {
        if (SerialOf(topic) is not { } serial) return;
        lock (_lock)
        {
            if (!_printers.TryGetValue(serial, out var p)) return;
            p.LastReport = _time.GetUtcNow();
        }
        Update(serial, m => m.Merge(json));
    }

    void Update(string serial, Action<BambuModel> change)
    {
        BambuStatus now;
        lock (_lock)
        {
            if (!_printers.TryGetValue(serial, out var p)) return;
            change(p.Model);
            now = p.Model.Status;
            if (now == p.Current) return;
            p.Current = now;
        }
        Changed?.Invoke(serial, now);
    }

    void UpdateAll(Action<BambuModel> change)
    {
        List<string> serials;
        lock (_lock) serials = _printers.Keys.ToList();
        foreach (var s in serials) Update(s, change);
    }

    void TakeWake()
    {
        lock (_lock)
            if (_wake.Task.IsCompleted) _wake = new(TaskCreationOptions.RunContinuationsAsynchronously);
    }

    /// <summary>Waits for the delay; returns early with the task that woke it (Reconfigure or <paramref name="also"/>).</summary>
    async Task<Task?> WaitAsync(TimeSpan delay, Task? also, CancellationToken ct)
    {
        Task wake;
        lock (_lock) wake = _wake.Task;
        using var stop = CancellationTokenSource.CreateLinkedTokenSource(ct);
        var sleep = Task.Delay(delay, _time, stop.Token);
        var tasks = also is null ? new[] { sleep, wake } : new[] { sleep, wake, also };
        var done = await Task.WhenAny(tasks).ConfigureAwait(false);
        stop.Cancel();
        ct.ThrowIfCancellationRequested();
        return done == sleep ? null : done;
    }
}
