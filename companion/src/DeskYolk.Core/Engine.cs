using DeskYolk.Core.Bambu;
using System.Globalization;
using System.Security.Cryptography;
using DeskYolk.Protocol;

namespace DeskYolk.Core;

/// <summary>
/// Feeds the board (stats once a second, now playing, album art, launcher buttons, settings) and carries
/// out its commands.
/// </summary>
public sealed class Engine
{
    static readonly TimeSpan StatsInterval = TimeSpan.FromSeconds(1);
    static readonly TimeSpan EnvInterval = TimeSpan.FromMinutes(10);

    readonly BoardConnection _conn;
    readonly IStatsSource _stats;
    readonly IMediaSource _media;
    readonly ILauncher _launcher;
    readonly Config _config;
    readonly TimeProvider _time;
    readonly IBambuSource? _bambu;
    readonly IPcControl? _pc;
    readonly IWeatherSource? _weather;
    readonly SemaphoreSlim _mediaLock = new(1, 1);
    uint _artSentId;  // art id the board holds this session; 0 = none
    (MediaInfo Info, byte[]? Art)? _latest;  // what to send next; read under _mediaLock so the newest always wins

    public Engine(BoardConnection conn, IStatsSource stats, IMediaSource media, ILauncher launcher, Config config, TimeProvider time,
        IBambuSource? bambu = null, IPcControl? pc = null, IWeatherSource? weather = null)
    {
        _pc = pc;
        _weather = weather;
        _conn = conn;
        _stats = stats;
        _media = media;
        _launcher = launcher;
        _config = config;
        _bambu = bambu;
        _time = time;
    }

    /// <summary>Something to tell the person, e.g. a launcher target that no longer exists.</summary>
    public event Action<string>? Notice;

    /// <summary>Whether the board shows a 24-hour clock; follows the Windows time format.</summary>
    public Func<bool> Clock24h { get; init; } = () => CultureInfo.CurrentCulture.DateTimeFormat.ShortTimePattern.Contains('H');

    /// <summary>Stops sending stats (tray "Pause Updates"). Commands from the board still work.</summary>
    public bool Paused { get; set; }

    public async Task RunAsync(CancellationToken ct)
    {
        _conn.StatusChanged += OnStatus;
        _conn.CommandReceived += OnCommand;
        _media.Changed += OnMedia;
        if (_bambu is not null) _bambu.Changed += OnBambu;
        if (_pc is not null) _pc.Changed += OnPcChanged;
        if (_weather is not null) _weather.Changed += OnWeather;
        try { await Task.WhenAll(StatsLoopAsync(ct), EnvLoopAsync(ct)).ConfigureAwait(false); }
        finally
        {
            _conn.StatusChanged -= OnStatus;
            _conn.CommandReceived -= OnCommand;
            _media.Changed -= OnMedia;
            if (_bambu is not null) _bambu.Changed -= OnBambu;
            if (_pc is not null) _pc.Changed -= OnPcChanged;
            if (_weather is not null) _weather.Changed -= OnWeather;
        }
    }

    async Task StatsLoopAsync(CancellationToken ct)
    {
        if (_conn.Status == ConnectionStatus.Connected) _ = SendSessionAsync();
        while (!ct.IsCancellationRequested)
        {
            try { await Task.Delay(StatsInterval, _time, ct).ConfigureAwait(false); }
            catch (OperationCanceledException) { return; }
            if (_conn.Status != ConnectionStatus.Connected || Paused) continue;
            PcStats s;
            try { s = _stats.Read(); }
            catch (Exception) { continue; }  // a sensor hiccup skips one tick
            await _conn.SendAsync(s).ConfigureAwait(false);
        }
    }

    /// <summary>Keeps the board's clock honest (it has no RTC battery and may lack internet).</summary>
    async Task EnvLoopAsync(CancellationToken ct)
    {
        while (!ct.IsCancellationRequested)
        {
            try { await Task.Delay(EnvInterval, _time, ct).ConfigureAwait(false); }
            catch (OperationCanceledException) { return; }
            if (_conn.Status == ConnectionStatus.Connected) await SendQuietlyAsync(Env()).ConfigureAwait(false);
        }
    }

    EnvMessage Env()
    {
        var now = _time.GetUtcNow();
        bool h24;
        try { h24 = Clock24h(); }
        catch (Exception) { h24 = true; }
        // The age lets the board expire weather that has stopped refreshing, even though it is resent.
        var wx = _weather?.Current;
        var fetched = _weather?.FetchedAt;
        int age = wx is not null && fetched is { } f ? (int)Math.Clamp((now - f).TotalSeconds, 0, int.MaxValue) : 0;
        return new EnvMessage(now.ToUnixTimeSeconds(), (int)_time.LocalTimeZone.GetUtcOffset(now).TotalSeconds, h24,
            wx, age);
    }

    PcCtlMessage? PcCtl()
    {
        if (_pc is null) return null;
        var s = _pc.Current;
        return new PcCtlMessage(s.MicMuted, s.Muted, s.Output, s.Mac, _config.HomeActions);
    }

    void OnWeather()
    {
        if (_conn.Status == ConnectionStatus.Connected) _ = SendQuietlyAsync(Env());
    }

    void OnPcChanged()
    {
        if (_conn.Status == ConnectionStatus.Connected && PcCtl() is { } m) _ = SendQuietlyAsync(m);
    }

    void OnStatus(ConnectionStatus s)
    {
        if (s == ConnectionStatus.Connected) _ = SendSessionAsync();
    }

    /// <summary>Everything a freshly connected board needs: buttons, settings, now playing.</summary>
    async Task SendSessionAsync()
    {
        await SettingsChangedAsync().ConfigureAwait(false);
        await SendMediaAsync(fresh: true).ConfigureAwait(false);
    }

    /// <summary>Every Bambu slot's status, after the printer list so the board knows the slots.</summary>
    async Task SendBambuAsync()
    {
        var printers = BoardPrinters();
        for (int i = 0; i < printers.Count; i++)
        {
            if (printers[i].Entry.Kind != PrinterEntry.Bambu) continue;
            var serial = printers[i].Entry.Serial;
            var st = _bambu is not null && !string.IsNullOrEmpty(serial) ? _bambu.Status(serial) : BambuStatus.NotSetUp;
            await _conn.SendAsync(st with { Slot = i }).ConfigureAwait(false);
        }
    }

    void OnBambu(string serial, BambuStatus s)
    {
        if (_conn.Status != ConnectionStatus.Connected) return;
        var printers = BoardPrinters();
        for (int i = 0; i < printers.Count; i++)
            if (printers[i].Entry.Kind == PrinterEntry.Bambu && printers[i].Entry.Serial == serial)
                _ = SendQuietlyAsync(s with { Slot = i });
    }

    /// <summary>The printers as the board's slots, in order.</summary>
    List<(PrinterEntry Entry, BoardPrinter Board)> BoardPrinters() =>
        _config.Printers.Take(Config.MaxPrinters)
            .Select(p => (p, new BoardPrinter(p.Kind, Trim(p.Name, Config.MaxPrinterName),
                p.Kind == PrinterEntry.Klipper ? p.Url : null, p.Kind == PrinterEntry.Klipper ? p.Key : null)))
            .ToList();

    /// <summary>At most <paramref name="max"/> UTF-8 bytes, cut on a character boundary.</summary>
    static string Trim(string s, int max)
    {
        s = s.Trim();
        while (System.Text.Encoding.UTF8.GetByteCount(s) > max)
            s = s[..^(s.Length > 1 && char.IsLowSurrogate(s[^1]) ? 2 : 1)];
        return s;
    }

    async Task SendQuietlyAsync(object msg)
    {
        try { await _conn.SendAsync(msg).ConfigureAwait(false); }
        catch (Exception) { /* a dropped link resends on reconnect */ }
    }

    /// <summary>Resends launcher buttons and board settings; call after the settings window saves.</summary>
    public async Task SettingsChangedAsync()
    {
        try
        {
            await SendAppsAsync().ConfigureAwait(false);
            await _conn.SendAsync(new BoardConfig(BoardPrinters().Select(p => p.Board).ToList(),
                _config.Brightness, _config.IdleDimS)).ConfigureAwait(false);
            await SendBambuAsync().ConfigureAwait(false);
            await _conn.SendAsync(Env()).ConfigureAwait(false);
            if (PcCtl() is { } pc) await _conn.SendAsync(pc).ConfigureAwait(false);
        }
        catch (Exception) { /* a dropped link resends on reconnect */ }
    }

    async Task SendAppsAsync()
    {
        var apps = _config.Apps.Take(Config.MaxApps).ToList();
        var slots = new List<AppSlot>(apps.Count);
        for (int i = 0; i < apps.Count; i++)
        {
            uint iconId = 0;
            byte[]? rgba = null;
            try { rgba = _launcher.IconRgba48(apps[i]); }
            catch (Exception) { }
            if (rgba is { Length: Frames.IconSize * Frames.IconSize * 4 })
            {
                var id = ContentId(rgba);
                if (await _conn.SendFrameAsync(Frames.Icon(id, Rgb565.FromRgba(rgba, Frames.IconSize, Frames.IconSize))).ConfigureAwait(false))
                    iconId = id;
            }
            slots.Add(new AppSlot((byte)i, apps[i].Name, iconId));
        }
        await _conn.SendAsync(new AppsMessage(slots)).ConfigureAwait(false);
    }

    void OnMedia(MediaInfo info, byte[]? art)
    {
        lock (_mediaLock) _latest = (info, art);
        _ = SendMediaAsync(fresh: false);
    }

    /// <summary>Sends now-playing; the art frame goes first, and only when the board doesn't hold it yet.</summary>
    async Task SendMediaAsync(bool fresh)
    {
        await _mediaLock.WaitAsync().ConfigureAwait(false);
        try
        {
            if (fresh) _artSentId = 0;
            MediaInfo info;
            byte[]? art;
            lock (_mediaLock) (info, art) = _latest ?? (_media.Current, _media.CurrentArt);
            uint artId = 0;
            if (art is { Length: Frames.ArtSize * Frames.ArtSize * 4 })
            {
                var id = ContentId(art);
                if (id == _artSentId || await _conn.SendFrameAsync(Frames.Art(id, Rgb565.FromRgba(art, Frames.ArtSize, Frames.ArtSize))).ConfigureAwait(false))
                {
                    _artSentId = id;
                    artId = id;
                }
            }
            await _conn.SendAsync(info with { ArtId = artId }).ConfigureAwait(false);
        }
        catch (Exception) { /* a dropped link resends on reconnect */ }
        finally { _mediaLock.Release(); }
    }

    /// <summary>Stable, non-zero id from an image's content, so an unchanged image is never resent.</summary>
    static uint ContentId(byte[] rgba)
    {
        var id = BitConverter.ToUInt32(SHA256.HashData(rgba), 0);
        return id == 0 ? 1 : id;
    }

    void OnCommand(Command c) => _ = HandleCommandAsync(c);

    async Task HandleCommandAsync(Command c)
    {
        try
        {
            switch (c.Cmd)
            {
                case "media.playpause": await _media.PlayPauseAsync().ConfigureAwait(false); break;
                case "media.next": await _media.NextAsync().ConfigureAwait(false); break;
                case "media.prev": await _media.PreviousAsync().ConfigureAwait(false); break;
                case "media.volume": await _media.SetVolumeAsync((byte)Math.Clamp(c.Value ?? 0, 0, 100)).ConfigureAwait(false); break;
                case "media.open": _pc?.OpenMusicApp(); break;
                case "app.launch": Launch(c.Slot); break;
                case "pc.mic_toggle": _pc?.MicToggle(); break;
                case "pc.mute_toggle": _pc?.MuteToggle(); break;
                case "pc.output_next": _pc?.OutputNext(); break;
                case "pc.lock": _pc?.Lock(); break;
                case "pc.sleep": _pc?.Sleep(); break;
                case "pc.screenshot": _pc?.Screenshot(); break;
            }
        }
        catch (Exception) { /* the media app went away: nothing to control */ }
    }

    void Launch(int? slot)
    {
        var apps = _config.Apps;
        if (slot is not { } i || i < 0 || i >= Math.Min(apps.Count, Config.MaxApps)) return;
        var app = apps[i];
        var result = _launcher.Launch(app);
        if (result == LaunchResult.NotFound) Notice?.Invoke($"Couldn't open {app.Name}: {app.Target} wasn't found. Check it in Settings.");
        else if (result == LaunchResult.Failed) Notice?.Invoke($"Couldn't open {app.Name}.");
    }
}
