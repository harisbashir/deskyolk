using DeskYolk.Core.Bambu;
using DeskYolk.Protocol;
using Microsoft.Extensions.Time.Testing;

namespace DeskYolk.Core.Tests;

sealed class FakeMqtt : IBambuMqtt
{
    public MqttConnectResult Result = MqttConnectResult.Ok;
    public string? Host, User, Password;
    public readonly List<string> Subscribed = new();
    public readonly List<(string Topic, string Payload)> Published = new();
    public bool Disposed;
    public event Action<string, string>? Message;
    public event Action? Disconnected;

    public Task<MqttConnectResult> ConnectAsync(string host, string username, string password, CancellationToken ct)
    {
        (Host, User, Password) = (host, username, password);
        return Task.FromResult(Result);
    }

    public Task SubscribeAsync(string topic, CancellationToken ct) { lock (Subscribed) Subscribed.Add(topic); return Task.CompletedTask; }

    public Task PublishAsync(string topic, string payload, CancellationToken ct)
    {
        lock (Published) Published.Add((topic, payload));
        return Task.CompletedTask;
    }

    public int Pushalls { get { lock (Published) return Published.Count(p => p.Payload.Contains("pushall")); } }
    public void Report(string json, string serial = "SER1") => Message?.Invoke($"device/{serial}/report", json);
    public void Drop() => Disconnected?.Invoke();
    public ValueTask DisposeAsync() { Disposed = true; return ValueTask.CompletedTask; }
}

public class BambuClientTests : IAsyncDisposable
{
    readonly FakeTimeProvider _time = new();
    readonly List<FakeMqtt> _made = new();
    readonly Queue<FakeMqtt> _next = new();
    readonly CancellationTokenSource _cts = new();
    readonly List<BambuStatus> _changes = new();
    BambuLogin? _login = new("42", "acc", ["SER1"], "global");
    readonly BambuClient _client;
    Task? _run;

    public BambuClientTests()
    {
        _client = new BambuClient(() =>
        {
            var m = _next.Count > 0 ? _next.Dequeue() : new FakeMqtt();
            lock (_made) _made.Add(m);
            return m;
        }, () => _login, _time);
        _client.Changed += (serial, s) => { if (serial == "SER1") lock (_changes) _changes.Add(s); };
    }

    BambuStatus Current => _client.Status("SER1");
    FakeMqtt Last { get { lock (_made) return _made[^1]; } }
    int Made { get { lock (_made) return _made.Count; } }
    void Start() => _run = _client.RunAsync(_cts.Token);

    /// <summary>Moves fake time a second at a time until the condition holds.</summary>
    async Task AdvanceUntil(Func<bool> cond, string what, TimeSpan max)
    {
        for (var t = TimeSpan.Zero; !cond(); t += TimeSpan.FromSeconds(1))
        {
            if (t > max) throw new TimeoutException($"{what} not within {max}");
            _time.Advance(TimeSpan.FromSeconds(1));
            await Task.Delay(2);
        }
    }

    async Task<FakeMqtt> ConnectedAsync()
    {
        Start();
        await Wait.Until(() => Made == 1 && Last.Pushalls == 1, "connect and pushall");
        return Last;
    }

    [Fact]
    public async Task NoLogin_StaysNotSetUp()
    {
        _login = null;
        Start();
        await Task.Delay(50);
        _time.Advance(TimeSpan.FromMinutes(5));
        await Task.Delay(50);
        Assert.Equal(0, Made);
        Assert.Equal(BambuPhase.NotSetUp, Current.Phase);
    }

    [Fact]
    public async Task Connect_UsesUidAndToken_SubscribesAndAsksForPushall()
    {
        var m = await ConnectedAsync();
        Assert.Equal("us.mqtt.bambulab.com", m.Host);
        Assert.Equal("u_42", m.User);
        Assert.Equal("acc", m.Password);
        Assert.Equal(["device/SER1/report"], m.Subscribed);
        Assert.Equal(("device/SER1/request", """{"pushing":{"sequence_id":"0","command":"pushall"}}"""), m.Published[0]);
    }

    [Fact]
    public async Task ChinaRegion_UsesChinaBroker()
    {
        _login = _login! with { Region = "china" };
        var m = await ConnectedAsync();
        Assert.Equal("cn.mqtt.bambulab.com", m.Host);
    }

    [Fact]
    public async Task Report_RaisesChanged()
    {
        var m = await ConnectedAsync();
        m.Report(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Fixtures", "bambu_pushall.json")));
        Assert.Equal(BambuPhase.Printing, Current.Phase);
        Assert.Equal(42, Current.Pct);
        lock (_changes) Assert.Equal(BambuPhase.Printing, _changes[^1].Phase);
    }

    [Fact]
    public async Task SameReportTwice_RaisesChangedOnce()
    {
        var m = await ConnectedAsync();
        int before;
        lock (_changes) before = _changes.Count;
        m.Report("""{"print":{"mc_percent":7}}""");
        m.Report("""{"print":{"mc_percent":7}}""");
        lock (_changes) Assert.Equal(before + 1, _changes.Count);
    }

    [Fact]
    public async Task AuthFailure_FlagsTokenExpired_AndWaitsForNewToken()
    {
        _next.Enqueue(new FakeMqtt { Result = MqttConnectResult.AuthFailed });
        Start();
        await Wait.Until(() => Current.TokenExpired, "token expired");
        Assert.Equal(BambuPhase.Offline, Current.Phase);
        _time.Advance(TimeSpan.FromMinutes(5));
        await Task.Delay(50);
        Assert.Equal(1, Made);  // no hammering the broker with a dead token

        _login = _login! with { AccessToken = "acc2" };
        _client.Reconfigure();
        await Wait.Until(() => Made == 2 && Last.Pushalls == 1, "reconnect");
        Assert.Equal("acc2", Last.Password);
        Assert.False(Current.TokenExpired);
    }

    [Fact]
    public async Task UnansweredPushall_MarksOffline()
    {
        var m = await ConnectedAsync();
        m.Report("""{"print":{"gcode_state":"IDLE"}}""");
        Assert.Equal(BambuPhase.Idle, Current.Phase);
        // Quiet for 5.5 min → second pushall; nobody answers within 30 s → off.
        await AdvanceUntil(() => m.Pushalls == 2, "second pushall", TimeSpan.FromMinutes(6));
        await AdvanceUntil(() => Current.Phase == BambuPhase.Offline, "offline", TimeSpan.FromSeconds(40));
        m.Report("""{"print":{"nozzle_temper":24}}""");
        Assert.Equal(BambuPhase.Idle, Current.Phase);
    }

    [Fact]
    public async Task NoAnswerAtAll_MarksOffline()
    {
        await ConnectedAsync();
        await AdvanceUntil(() => Current.Phase == BambuPhase.Offline, "offline", TimeSpan.FromSeconds(40));
    }

    [Fact]
    public async Task Drop_MarksOffline_AndReconnects()
    {
        var m = await ConnectedAsync();
        m.Report("""{"print":{"gcode_state":"RUNNING"}}""");
        m.Drop();
        await Wait.Until(() => Current.Phase == BambuPhase.Offline, "offline");
        await AdvanceUntil(() => Made == 2 && Last.Pushalls == 1, "reconnect", TimeSpan.FromSeconds(15));
        Assert.True(m.Disposed);
    }

    [Fact]
    public async Task ConnectFailure_BacksOff()
    {
        for (int i = 0; i < 3; i++) _next.Enqueue(new FakeMqtt { Result = MqttConnectResult.Failed });
        Start();
        await Wait.Until(() => Made == 1, "first try");
        await AdvanceUntil(() => Made == 2, "second try", TimeSpan.FromSeconds(11));
        // The wait doubles: nothing for the next 15 s, then a third try by 20 s.
        _time.Advance(TimeSpan.FromSeconds(15));
        await Task.Delay(50);
        Assert.Equal(2, Made);
        await AdvanceUntil(() => Made == 3, "third try", TimeSpan.FromSeconds(6));
    }

    [Fact]
    public async Task PrinterPickedButSignedOut_ShowsSignedOut_WithoutConnecting()
    {
        _login = _login! with { AccessToken = "" };
        Start();
        await Wait.Until(() => Current.TokenExpired, "signed out");
        Assert.Equal(BambuPhase.Offline, Current.Phase);
        Assert.Equal(0, Made);
    }

    [Fact]
    public async Task SignOut_GoesBackToNotSetUp()
    {
        var m = await ConnectedAsync();
        _login = null;
        _client.Reconfigure();
        await Wait.Until(() => Current.Phase == BambuPhase.NotSetUp && m.Disposed, "not set up");
    }

    [Fact]
    public async Task SeveralPrinters_OneSession_EachTrackedByTopic()
    {
        _login = _login! with { Serials = ["SER1", "SER2"] };
        Start();
        await Wait.Until(() => Made == 1 && Last.Pushalls == 2, "connect and two pushalls");
        var m = Last;
        Assert.Equal(["device/SER1/report", "device/SER2/report"], m.Subscribed);
        m.Report("""{"print":{"gcode_state":"RUNNING","mc_percent":5}}""", "SER2");
        m.Report("""{"print":{"gcode_state":"IDLE"}}""", "SER1");
        m.Report("""{"print":{"gcode_state":"RUNNING"}}""", "NOT_WATCHED");
        Assert.Equal(BambuPhase.Printing, _client.Status("SER2").Phase);
        Assert.Equal(5, _client.Status("SER2").Pct);
        Assert.Equal(BambuPhase.Idle, _client.Status("SER1").Phase);
        Assert.Equal(BambuPhase.NotSetUp, _client.Status("NOT_WATCHED").Phase);
    }

    [Fact]
    public async Task OnlyTheSilentPrinter_GoesOffline()
    {
        _login = _login! with { Serials = ["SER1", "SER2"] };
        Start();
        await Wait.Until(() => Made == 1 && Last.Pushalls == 2, "connect");
        Last.Report("""{"print":{"gcode_state":"IDLE"}}""", "SER1");
        await AdvanceUntil(() => _client.Status("SER2").Phase == BambuPhase.Offline, "SER2 offline", TimeSpan.FromSeconds(40));
        Assert.Equal(BambuPhase.Idle, _client.Status("SER1").Phase);
    }

    [Fact]
    public async Task RemovedPrinter_GoesBackToNotSetUp_AndSessionResubscribes()
    {
        _login = _login! with { Serials = ["SER1", "SER2"] };
        var removed = new List<string>();
        _client.Changed += (serial, s) => { if (s.Phase == BambuPhase.NotSetUp) lock (removed) removed.Add(serial); };
        Start();
        await Wait.Until(() => Made == 1 && Last.Pushalls == 2, "connect");
        _login = _login with { Serials = ["SER1"] };
        _client.Reconfigure();
        await Wait.Until(() => Made == 2 && Last.Pushalls == 1, "resubscribe");
        Assert.Equal(["device/SER1/report"], Last.Subscribed);
        lock (removed) Assert.Contains("SER2", removed);
    }

    public async ValueTask DisposeAsync()
    {
        _cts.Cancel();
        if (_run is not null) await Task.WhenAny(_run, Task.Delay(2000));
    }
}
