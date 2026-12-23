using DeskYolk.Companion.Windows;
using DeskYolk.Core;
using DeskYolk.Core.Bambu;
using DeskYolk.Protocol;

namespace DeskYolk.Companion;

/// <summary>The tray icon and everything behind it: connection, engine, Bambu session, settings.</summary>
sealed class TrayApp : ApplicationContext
{
    static readonly TimeSpan BambuCheckEvery = TimeSpan.FromHours(6);

    readonly SynchronizationContext _ui;
    readonly string _configPath = Config.DefaultPath;
    readonly SecretStore _secrets = new();
    readonly DpapiTokenStore _tokens = new();
    readonly NotifyIcon _tray;
    readonly ToolStripMenuItem _statusItem, _pauseItem;
    readonly CancellationTokenSource _cts = new();
    readonly System.Windows.Forms.Timer _bambuTimer = new() { Interval = (int)BambuCheckEvery.TotalMilliseconds };
    readonly BoardConnection _conn;
    readonly BambuClient _bambuClient;
    Engine? _engine;
    WindowsPcControl? _pc;
    readonly WeatherService _weather;
    IStatsSource? _stats;
    SmtcMediaSource? _media;
    BoardEndpoint? _endpoint;
    readonly UsbPreference _usbPreference = new();
    readonly System.Windows.Forms.Timer _usbTimer = new() { Interval = 5000 };
    SettingsForm? _settings;
    PairDialog? _pairDialog;
    Icon? _icon;

    public Config Config { get; }
    public HttpClient Http { get; } = new() { Timeout = TimeSpan.FromSeconds(15) };
    public BambuAuth Bambu { get; private set; }
    public Updater Updater { get; }
    public static Version AppVersion { get; } =
        typeof(TrayApp).Assembly.GetName().Version is { } v ? new Version(v.Major, v.Minor, Math.Max(0, v.Build)) : new Version(0, 0, 0);
    public bool Connected => _conn.Status == ConnectionStatus.Connected;
    public string? BoardFirmware => _conn.BoardFirmware;
    public event Action? StatusChanged;

    public TrayApp()
    {
        _ui = SynchronizationContext.Current ?? new WindowsFormsSynchronizationContext();
        Config = Config.Load(_configPath);
        _secrets.Load(Config.Printers);
        if (Config.Migrated)  // pin the new printer ids, which the stored keys are now filed under
        {
            try { Config.Save(_configPath); _secrets.Save(Config.Printers); }
            catch (Exception) { }  // the tray isn't up yet; the next settings save tries again
        }
        Bambu = NewBambu(Config.BambuRegion);
        _bambuClient = new BambuClient(() => new MqttNetBambu(), BambuLoginNow, TimeProvider.System);
        Updater = new Updater(Http);
        _weather = new WeatherService(Http, Config, TimeProvider.System);

        _statusItem = new ToolStripMenuItem("Starting…") { Enabled = false };
        _pauseItem = new ToolStripMenuItem("Pause Updates", null, (_, _) => TogglePause()) { CheckOnClick = false };
        var menu = new ContextMenuStrip();
        menu.Items.AddRange([
            _statusItem,
            new ToolStripSeparator(),
            new ToolStripMenuItem("Open Settings…", null, (_, _) => OpenSettings()) { Font = new Font(menu.Font, FontStyle.Bold) },
            _pauseItem,
            new ToolStripSeparator(),
            new ToolStripMenuItem("Quit DeskYolk", null, (_, _) => Quit()),
        ]);
        _tray = new NotifyIcon { ContextMenuStrip = menu, Visible = true, Text = "DeskYolk" };
        _tray.DoubleClick += (_, _) => OpenSettings();

        _conn = new BoardConnection(
            () => new DiscoveringTransport(Config, ep => _endpoint = ep), Config, new DpapiKeyStore(), TimeProvider.System);
        _conn.StatusChanged += _ => Post(OnStatus);
        _conn.PairCodeRequested += _ => Post(ShowPairDialog);
        _conn.Notice += m => Post(() => Notify(m));

        _bambuTimer.Tick += async (_, _) => await CheckBambuAsync();
        // USB is preferred: when the cable goes in while on Wi-Fi, move over (not mid-update).
        _usbTimer.Tick += (_, _) =>
        {
            if (_otaGate.CurrentCount == 0) return;
            if (_usbPreference.ShouldSwitch(_endpoint, Connected, Discovery.FindCh340Port())) _conn.Reconnect();
        };
        _usbTimer.Start();
        var firstCheck = new System.Windows.Forms.Timer { Interval = 60_000 };
        firstCheck.Tick += async (_, _) => { firstCheck.Stop(); firstCheck.Dispose(); await CheckUpdatesQuietlyAsync(); };
        firstCheck.Start();
        OnStatus();
        _ = StartAsync();
    }

    async Task StartAsync()
    {
        // Sensors and media can be slow or missing on some PCs; the board still works without them.
        try { _stats = await Task.Run(() => (IStatsSource)new LhmStatsSource()); }
        catch (Exception) { _stats = new NoStats(); }
        IMediaSource media;
        try { media = _media = await SmtcMediaSource.CreateAsync(); }
        catch (Exception) { media = new NoMedia(); }

        try { _pc = await Task.Run(() => new WindowsPcControl()); }
        catch (Exception) { _pc = null; }  // the board's PC actions show as unavailable

        _engine = new Engine(_conn, _stats, media, new ProcessLauncher(), Config, TimeProvider.System, _bambuClient, _pc, _weather);
        _engine.Notice += m => Post(() => Notify(m));
        _ = Task.Run(() => _conn.RunAsync(_cts.Token));
        _ = Task.Run(() => _engine.RunAsync(_cts.Token));
        _ = Task.Run(() => _bambuClient.RunAsync(_cts.Token));
        _ = Task.Run(() => _weather.RunAsync(_cts.Token));

        _bambuTimer.Start();
        OfferPawnIo();
        await CheckBambuAsync();
        _updateTimer.Tick += async (_, _) => await CheckUpdatesQuietlyAsync();
        _updateTimer.Start();
    }

    // ---------- updates ----------

    readonly System.Windows.Forms.Timer _updateTimer = new() { Interval = (int)TimeSpan.FromHours(24).TotalMilliseconds };
    readonly SemaphoreSlim _otaGate = new(1, 1);
    bool _toldAbout;

    /// <summary>Once a day (and a minute after start), mentions a newer release in a notification. Never downloads by itself.</summary>
    async Task CheckUpdatesQuietlyAsync()
    {
        try
        {
            if (await Updater.LatestAsync() is not { } r || _toldAbout) return;
            bool appOld = r.Version > AppVersion && r.AppUrl is not null;
            bool boardOld = Updater.ParseVersion(BoardFirmware) is { } fw && r.Version > fw && r.FirmwareUrl is not null;
            if (!appOld && !boardOld) return;
            _toldAbout = true;
            Notify($"DeskYolk {r.Version.ToString(3)} is available. Open Settings › Board to update.");
        }
        catch (Exception) { /* offline or rate-limited: try again tomorrow */ }
    }

    /// <summary>Downloads the release's firmware and pushes it to the board. Returns the outcome in words.</summary>
    public async Task<(bool Ok, string Message)> UpdateFirmwareAsync(ReleaseInfo r, IProgress<int> percent, CancellationToken ct)
    {
        if (r.FirmwareUrl is null) return (false, "This release has no firmware file.");
        if (!await _otaGate.WaitAsync(0, ct)) return (false, "An update is already running.");
        try
        {
            byte[] image;
            try { image = await Updater.DownloadAsync(r.FirmwareUrl, r.FirmwareSha256, null, ct); }
            catch (InvalidDataException e) { return (false, e.Message); }
            catch (Exception) { return (false, "Couldn't download the firmware. Check your internet connection and try again."); }
            var result = await new OtaPusher().PushAsync(_conn, new MemoryStream(image), percent, ct, r.Version.ToString(3));
            return result switch
            {
                OtaResult.Ok => (true, $"DeskYolk is now on version {r.Version.ToString(3)}."),
                OtaResult.Rejected => (false, "DeskYolk didn't accept the update and is still on its old version. Try again."),
                OtaResult.Interrupted => (false, "The update was interrupted. DeskYolk is still on its old version. Check its connection and try again."),
                OtaResult.Timeout => (false, "DeskYolk hasn't come back after updating. If its screen stays dark, unplug it and plug it back in."),
                OtaResult.NeedsWifi => (false, "DeskYolk isn't connected. Connect it by USB or Wi-Fi, then try again."),
                _ => (false, "The update didn't finish."),
            };
        }
        finally { _otaGate.Release(); }
    }

    /// <summary>Downloads the new DeskYolk.exe, swaps it in and restarts. Returns a message only when it couldn't.</summary>
    public async Task<string?> UpdateAppAsync(ReleaseInfo r, CancellationToken ct)
    {
        if (r.AppUrl is null) return "This release has no app file.";
        if (!Install.IsInstalledCopy) return "Updates work on the installed copy only. Open DeskYolk from the Start menu or the tray.";
        byte[] exe;
        try { exe = await Updater.DownloadAsync(r.AppUrl, r.AppSha256, null, ct); }
        catch (InvalidDataException e) { return e.Message; }
        catch (Exception) { return "Couldn't download the update. Check your internet connection and try again."; }
        bool restarting;
        try { restarting = Install.StageUpdate(exe); }
        catch (Exception e) { return $"Couldn't save the update: {e.Message}"; }
        if (!restarting) return "The update is saved and will be used the next time DeskYolk starts.";
        Quit();
        return null;
    }

    // ---------- status ----------

    public string StatusText => _conn.Status switch
    {
        ConnectionStatus.Connected => _endpoint is { Host: not null } ? $"Connected over Wi-Fi ({_endpoint})"
                                     : _endpoint is { SerialPort: not null } ? $"Connected over USB ({_endpoint})" : "Connected",
        ConnectionStatus.NeedsPairing => "Waiting for pairing code",
        ConnectionStatus.Connecting => "Connecting…",
        ConnectionStatus.Searching => "Looking for DeskYolk…",
        _ => "DeskYolk not found. Retrying…",
    };

    void OnStatus()
    {
        var text = (_engine?.Paused ?? false) ? $"{StatusText} – paused" : StatusText;
        _statusItem.Text = text;
        var tip = $"DeskYolk: {text}";
        _tray.Text = tip.Length > 127 ? tip[..127] : tip;
        var old = _icon;
        _icon = DrawIcon(_conn.Status);
        _tray.Icon = _icon;
        old?.Dispose();
        if (_conn.Status != ConnectionStatus.NeedsPairing) _pairDialog?.Close();
        StatusChanged?.Invoke();
    }

    /// <summary>The logo with a coloured status dot (the tooltip says the status in words).</summary>
    static Icon DrawIcon(ConnectionStatus s) => Brand.TrayIcon(s switch
    {
        ConnectionStatus.Connected => Color.FromArgb(0x30, 0xD1, 0x58),
        ConnectionStatus.NeedsPairing => Color.FromArgb(0x0A, 0x84, 0xFF),
        ConnectionStatus.Offline => Color.FromArgb(0x8E, 0x8E, 0x93),
        _ => Color.FromArgb(0xFF, 0x9F, 0x0A),
    });

    // ---------- pairing ----------

    void ShowPairDialog()
    {
        if (_pairDialog is not null) { _pairDialog.Activate(); return; }
        _pairDialog = new PairDialog(_conn.PairAsync);
        _pairDialog.FormClosed += (_, _) =>
        {
            if (_pairDialog?.DialogResult == DialogResult.OK) Notify("Paired. DeskYolk now shows this PC.");
            _pairDialog = null;
        };
        _pairDialog.Show();
        _pairDialog.Activate();
    }

    public void Unpair() => _conn.Unpair();

    // ---------- settings ----------

    // ---------- sensors ----------

    /// <summary>Asks once whether to install PawnIO, which CPU temperature and fan speeds need.</summary>
    void OfferPawnIo()
    {
        if (!Install.IsInstalledCopy || !Windows.Elevation.IsElevated || Config.PawnIoDeclined || Windows.PawnIoSetup.Installed) return;
        var answer = MessageBox.Show(
            "DeskYolk can show your CPU temperature and fan speeds, but Windows needs the free PawnIO driver to read them.\n\n" +
            "Install PawnIO now? It's downloaded from its official GitHub page and installed in a few seconds.",
            "DeskYolk", MessageBoxButtons.YesNo, MessageBoxIcon.Question);
        if (answer == DialogResult.Yes) { _ = InstallPawnIoAsync(); return; }
        Config.PawnIoDeclined = true;
        try { Config.Save(_configPath); } catch (Exception) { }
    }

    /// <summary>Installs PawnIO, then restarts so the sensors are read through it. Null on success, else the problem.</summary>
    public async Task<string?> InstallPawnIoAsync()
    {
        var error = await Windows.PawnIoSetup.InstallAsync(Http);
        if (error is not null) { Notify(error); return error; }
        if (Install.Restart()) { Quit(); return null; }
        Notify("PawnIO is installed. Quit DeskYolk and open it again to show CPU temperature and fan speeds.");
        return null;
    }

    void OpenSettings()
    {
        if (_settings is { IsDisposed: false }) { _settings.Activate(); return; }
        _settings = new SettingsForm(this);
        _settings.FormClosed += (_, _) => _settings = null;
        _settings.Show();
        _settings.Activate();
    }

    public async Task SettingsSavedAsync(bool addressChanged)
    {
        SaveSettingsFiles();
        _bambuClient.Reconfigure();  // signed out, or different printers
        if (addressChanged) _conn.Reconnect();
        else if (_engine is not null) await _engine.SettingsChangedAsync();
    }

    void SaveSettingsFiles()
    {
        try
        {
            Config.Save(_configPath);
            _secrets.Save(Config.Printers);
        }
        catch (Exception e) { Notify($"Couldn't save settings: {e.Message}"); }
    }

    /// <summary>Call after the weather city or units change.</summary>
    public void WeatherSettingsChanged() => _weather.Reconfigure();

    /// <summary>Call after signing in to Bambu Lab.</summary>
    public void BambuSignedIn() => _bambuClient.Reconfigure();

    /// <summary>The Bambu printers picked in Settings and the current tokens; an empty token means signed out.</summary>
    BambuLogin? BambuLoginNow()
    {
        var serials = BambuSerials();
        if (serials.Count == 0) return null;
        BambuTokens? t = null;
        try { t = Bambu.Tokens; }
        catch (Exception) { }
        return new BambuLogin(t?.Uid ?? "", t?.Access ?? "", serials, Config.BambuRegion);
    }

    List<string> BambuSerials() => Config.Printers.ToArray()  // Settings swaps the list on the UI thread
        .Where(p => p.Kind == PrinterEntry.Bambu && !string.IsNullOrWhiteSpace(p.Serial))
        .Select(p => p.Serial!.Trim())
        .Distinct(StringComparer.OrdinalIgnoreCase)
        .ToList();

    public void UseBambuRegion(string region)
    {
        if (string.Equals(region, Config.BambuRegion, StringComparison.OrdinalIgnoreCase)) return;
        Config.BambuRegion = region;
        Bambu = NewBambu(region);
        _bambuClient.Reconfigure();
    }

    BambuAuth NewBambu(string region)
    {
        var auth = new BambuAuth(Http, _tokens, region);
        auth.SignInNeeded += () => Post(() =>
        {
            _bambuClient.Reconfigure();
            if (Config.Printers.Any(p => p.Kind == PrinterEntry.Bambu))
                Notify("Bambu Lab signed you out. Open Settings › Printers to sign in again.");
        });
        return auth;
    }

    async Task CheckBambuAsync()
    {
        if (Bambu.Tokens is null) return;
        var before = Bambu.Tokens?.Access;
        await Bambu.RefreshIfNeededAsync(DateTimeOffset.UtcNow);
        if (Bambu.Tokens?.Access != before) _bambuClient.Reconfigure();
    }

    // ---------- misc ----------

    void TogglePause()
    {
        if (_engine is null) return;
        _engine.Paused = !_engine.Paused;
        _pauseItem.Checked = _engine.Paused;
        OnStatus();
    }

    void Notify(string message) => _tray.ShowBalloonTip(5000, "DeskYolk", message, ToolTipIcon.None);

    void Post(Action a) => _ui.Post(_ => a(), null);

    void Quit()
    {
        _cts.Cancel();
        _bambuTimer.Stop();
        _tray.Visible = false;
        _tray.Dispose();
        _icon?.Dispose();
        try { _stats?.Dispose(); } catch (Exception) { }
        try { _media?.Dispose(); } catch (Exception) { }
        try { _pc?.Dispose(); } catch (Exception) { }
        ExitThread();
    }

    sealed class NoStats : IStatsSource
    {
        public PcStats Read() => throw new InvalidOperationException("no sensors");  // the engine skips the tick
        public void Dispose() { }
    }

    sealed class NoMedia : IMediaSource
    {
        public event Action<MediaInfo, byte[]?>? Changed { add { } remove { } }
        public MediaInfo Current => MediaInfo.Nothing;
        public byte[]? CurrentArt => null;
        public Task PlayPauseAsync() => Task.CompletedTask;
        public Task NextAsync() => Task.CompletedTask;
        public Task PreviousAsync() => Task.CompletedTask;
        public Task SetVolumeAsync(byte percent) => Task.CompletedTask;
    }
}
