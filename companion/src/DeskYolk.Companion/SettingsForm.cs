using DeskYolk.Core;
using DeskYolk.Core.Bambu;

namespace DeskYolk.Companion;

/// <summary>DeskYolk settings: Board, Home, Apps, Printers, Display. OK/Apply save and push to the board.</summary>
sealed class SettingsForm : Form
{
    static readonly (string Label, ushort Seconds)[] DimChoices =
        [("Never", 0), ("After 1 minute", 60), ("After 2 minutes", 120), ("After 5 minutes", 300),
         ("After 10 minutes", 600), ("After 30 minutes", 1800)];

    readonly TrayApp _app;
    readonly Config _config;

    // Board
    readonly Label _boardStatus = Ui.Text("");
    readonly Label _firmware = Ui.Text("");
    readonly TextBox _address = Ui.Field(220, "Automatic");
    readonly Label _updateStatus = Ui.Status();
    readonly ProgressBar _updateProgress = new() { Width = 300, Visible = false, Margin = new Padding(0, 4, 0, 4) };
    readonly Button _checkUpdates, _updateApp, _updateFirmware;
    ReleaseInfo? _release;
    CancellationTokenSource? _updateCts;
    // Apps
    readonly ListView _apps = new() { View = View.Details, FullRowSelect = true, HideSelection = false, MultiSelect = false, Width = 440, Height = 170, HeaderStyle = ColumnHeaderStyle.Nonclickable };
    readonly List<AppEntry> _appList;
    readonly Button _addApp, _editApp, _removeApp, _upApp, _downApp;
    // Printers
    readonly ListView _printers = new() { View = View.Details, FullRowSelect = true, HideSelection = false, MultiSelect = false, Width = 440, Height = 150, HeaderStyle = ColumnHeaderStyle.Nonclickable };
    readonly List<PrinterEntry> _printerList;
    readonly Button _addPrinter, _editPrinter, _removePrinter, _upPrinter, _downPrinter;
    IReadOnlyList<BambuDevice> _bambuDevices = [];
    readonly Label _bambuStatus = Ui.Text("");
    readonly ComboBox _region = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 140 };
    readonly Button _signIn;
    readonly Label _bambuNote = Ui.Status();
    // Home
    readonly TextBox _city = Ui.Field(220, "Springfield");
    readonly ComboBox _units = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 140 };
    readonly Label _cityStatus = Ui.Status();
    readonly ComboBox[] _homeActions = Enumerable.Range(0, 3)
        .Select(_ => new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = 140 }).ToArray();
    readonly Label _homeStatus = Ui.Status();
    // Display
    readonly TrackBar _brightness = new() { Minimum = 10, Maximum = 255, TickFrequency = 25, Width = 300 };
    readonly Label _brightnessValue = Ui.Text("");
    readonly ComboBox _dim = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 200 };

    public SettingsForm(TrayApp app)
    {
        _app = app;
        _config = app.Config;
        _appList = _config.Apps.Take(Config.MaxApps).ToList();
        _printerList = _config.Printers.Take(Config.MaxPrinters).Select(p => p.Clone()).ToList();

        Text = "DeskYolk Settings";
        Icon = Brand.AppIcon;
        Font = SystemFonts.MessageBoxFont;
        AutoScaleMode = AutoScaleMode.Dpi;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(520, 520);

        _addApp = Ui.Button("Add…", (_, _) => EditApp(-1));
        _editApp = Ui.Button("Edit…", (_, _) => EditApp(Selected));
        _removeApp = Ui.Button("Remove", (_, _) => { if (Selected >= 0) { _appList.RemoveAt(Selected); FillApps(-1); } });
        _upApp = Ui.Button("Move Up", (_, _) => MoveApp(-1));
        _downApp = Ui.Button("Move Down", (_, _) => MoveApp(1));
        _addPrinter = Ui.Button("Add…", (_, _) => EditPrinter(-1));
        _editPrinter = Ui.Button("Edit…", (_, _) => EditPrinter(SelectedPrinter));
        _removePrinter = Ui.Button("Remove", (_, _) => { if (SelectedPrinter >= 0) { _printerList.RemoveAt(SelectedPrinter); FillPrinters(-1); } });
        _upPrinter = Ui.Button("Move Up", (_, _) => MovePrinter(-1));
        _downPrinter = Ui.Button("Move Down", (_, _) => MovePrinter(1));
        _signIn = Ui.Button("Sign In…", async (_, _) => await SignInOrOutAsync());
        _checkUpdates = Ui.Button("Check for Updates", async (_, _) => await CheckUpdatesAsync());
        _updateApp = Ui.Button("Update App", async (_, _) => await UpdateAppAsync());
        _updateFirmware = Ui.Button("Update Firmware…", async (_, _) => await UpdateFirmwareAsync());
        _updateApp.Visible = _updateFirmware.Visible = false;

        var tabs = new TabControl { Dock = DockStyle.Fill };
        tabs.TabPages.Add(Page("Board", BoardTab()));
        tabs.TabPages.Add(Page("Home", HomeTab()));
        tabs.TabPages.Add(Page("Apps", AppsTab()));
        tabs.TabPages.Add(Page("Printers", PrintersTab()));
        tabs.TabPages.Add(Page("Display", DisplayTab()));

        var ok = Ui.Button("OK", (_, _) => { if (Save()) Close(); });
        var cancel = Ui.Button("Cancel", (_, _) => Close());
        var apply = Ui.Button("Apply", (_, _) => Save());
        AcceptButton = ok;
        CancelButton = cancel;
        var buttons = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Bottom, AutoSize = true, Padding = new Padding(8) };
        buttons.Controls.AddRange([apply, cancel, ok]);

        Controls.Add(tabs);
        Controls.Add(buttons);
        LoadValues();
        Theme.Attach(this);

        _app.StatusChanged += OnStatus;
        FormClosed += (_, _) => _app.StatusChanged -= OnStatus;
        FormClosing += (_, e) =>
        {
            if (_updateCts is null) return;
            e.Cancel = true;  // closing mid-push would abort it; the board keeps its old firmware either way, but say why
            MessageBox.Show(this, "Wait for the firmware update to finish before closing Settings.", "DeskYolk",
                MessageBoxButtons.OK, MessageBoxIcon.Information);
        };
        _ = RefreshPrintersAsync();
    }

    static TabPage Page(string title, Control content)
    {
        var p = new TabPage(title) { UseVisualStyleBackColor = true };
        p.Controls.Add(content);
        return p;
    }

    // ---------- Board ----------

    static string SensorNote() =>
        !Windows.Elevation.IsElevated
            ? "CPU temperature and fan speeds need admin rights. Quit DeskYolk, open it again and choose Yes when Windows asks."
            : !Windows.PawnIoSetup.Installed
                ? "CPU temperature and fan speeds need the free PawnIO driver. DeskYolk can install it and then restart."
                : "Reading CPU temperature and fan speeds. A board that doesn't report a fan shows \u2014 on DeskYolk.";

    Control SensorSection()
    {
        var status = Ui.Status();
        if (!Windows.Elevation.IsElevated || Windows.PawnIoSetup.Installed) return Ui.Stack(Ui.Hint(SensorNote()));
        Button install = null!;
        install = Ui.Button("Install PawnIO", async (_, _) =>
        {
            install.Enabled = false;
            status.Text = "Installing PawnIO…";
            status.ForeColor = Theme.SecondaryText;
            var error = await _app.InstallPawnIoAsync();
            if (IsDisposed) return;
            install.Enabled = error is not null;
            Ui.Report(status, error is null, error ?? "PawnIO is installed. DeskYolk is restarting.");
        });
        return Ui.Stack(Ui.Hint(SensorNote()), install, status);
    }

    Control BoardTab() => Ui.Stack(
        Ui.Heading("Connection"),
        _boardStatus,
        _firmware,
        Ui.Heading("Address"),
        _address,
        Ui.Hint("Leave empty and DeskYolk is found automatically: over USB when it's plugged into this PC, else as deskyolk.local on Wi-Fi. " +
                "If it isn't found (some networks and firewalls block this), enter the address shown in DeskYolk's Settings, like 192.168.1.40."),
        Ui.Heading("Sensors"),
        SensorSection(),
        Ui.Heading("Updates"),
        Ui.Text($"DeskYolk for Windows {TrayApp.AppVersion.ToString(3)}"),
        Ui.Row(_checkUpdates, _updateApp, _updateFirmware),
        _updateProgress,
        _updateStatus,
        Ui.Heading("Pairing"),
        Ui.Hint("Unpair to connect a different DeskYolk or to pair again. DeskYolk will show a new code."),
        Ui.Button("Unpair This PC…", (_, _) =>
        {
            if (MessageBox.Show(this, "Unpair this PC from DeskYolk?\n\nYou'll need to enter a new code from DeskYolk's screen to connect again.",
                    "Unpair DeskYolk", MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) == DialogResult.Yes)
                _app.Unpair();
        }));

    void OnStatus()
    {
        if (IsHandleCreated) BeginInvoke(UpdateBoard);
    }

    void UpdateBoard()
    {
        _boardStatus.Text = _app.StatusText;
        _firmware.Text = _app.BoardFirmware is { } fw ? $"Firmware {fw}" : "Firmware: not connected";
    }

    // ---------- Updates ----------

    async Task CheckUpdatesAsync()
    {
        _checkUpdates.Enabled = false;
        _updateStatus.Text = "Checking…";
        _updateStatus.ForeColor = Theme.SecondaryText;
        try { _release = await _app.Updater.LatestAsync(); }
        catch (Exception) { Ui.Report(_updateStatus, false, "Couldn't reach GitHub. Check your internet connection and try again."); return; }
        finally { _checkUpdates.Enabled = true; }
        ShowRelease();
    }

    void ShowRelease()
    {
        var r = _release;
        var board = Updater.ParseVersion(_app.BoardFirmware);
        bool appOld = r is { AppUrl: not null } && r.Version > TrayApp.AppVersion;
        bool boardOld = r is { FirmwareUrl: not null } && board is not null && r.Version > board;
        _updateApp.Visible = appOld;
        _updateFirmware.Visible = boardOld;
        if (r is null) { Ui.Report(_updateStatus, true, "No releases are published yet."); return; }
        var v = r.Version.ToString(3);
        if (appOld && boardOld) Ui.Report(_updateStatus, true, $"Version {v} is available for the app and for DeskYolk.");
        else if (appOld) Ui.Report(_updateStatus, true, $"Version {v} of the app is available.");
        else if (boardOld) Ui.Report(_updateStatus, true, $"Firmware {v} is available for DeskYolk.");
        else if (board is null && r.FirmwareUrl is not null) Ui.Report(_updateStatus, true, $"The app is up to date. Connect DeskYolk to check its firmware.");
        else Ui.Report(_updateStatus, true, $"Everything is up to date (version {v}).");
    }

    async Task UpdateAppAsync()
    {
        if (_release is null) return;
        _updateApp.Enabled = false;
        _updateStatus.Text = "Downloading…";
        _updateStatus.ForeColor = Theme.SecondaryText;
        var problem = await _app.UpdateAppAsync(_release, CancellationToken.None);
        if (problem is not null && !IsDisposed) { Ui.Report(_updateStatus, false, problem); _updateApp.Enabled = true; }
    }

    async Task UpdateFirmwareAsync()
    {
        if (_release is null) return;
        if (!_app.Connected)
        {
            Ui.Report(_updateStatus, false, "DeskYolk isn't connected. Connect it, then try again.");
            return;
        }
        if (MessageBox.Show(this, $"Update DeskYolk to firmware {_release.Version.ToString(3)}?\n\n" +
                "This takes about a minute. DeskYolk restarts at the end. Keep it powered and connected until it's done.",
                "Update Firmware", MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK) return;

        _updateCts = new CancellationTokenSource();
        _checkUpdates.Enabled = _updateFirmware.Enabled = false;
        _updateProgress.Value = 0;
        _updateProgress.Visible = true;
        _updateStatus.Text = "Updating firmware…";
        _updateStatus.ForeColor = Theme.SecondaryText;
        var progress = new Progress<int>(p => { if (!IsDisposed) _updateProgress.Value = Math.Clamp(p, 0, 100); });
        var (ok, message) = await _app.UpdateFirmwareAsync(_release, progress, _updateCts.Token);
        _updateCts.Dispose();
        _updateCts = null;
        if (IsDisposed) return;
        _updateProgress.Visible = false;
        _checkUpdates.Enabled = _updateFirmware.Enabled = true;
        Ui.Report(_updateStatus, ok, message);
        if (ok) _updateFirmware.Visible = false;
    }

    // ---------- Apps ----------

    Control AppsTab()
    {
        _apps.Columns.Add("Name", 140);
        _apps.Columns.Add("Opens", 280);
        _apps.SelectedIndexChanged += (_, _) => UpdateAppButtons();
        _apps.DoubleClick += (_, _) => EditApp(Selected);
        return Ui.Stack(
            Ui.Hint($"Up to {Config.MaxApps} buttons on DeskYolk's PC page, in this order."),
            _apps,
            Ui.Row(_addApp, _editApp, _removeApp),
            Ui.Row(_upApp, _downApp));
    }

    int Selected => _apps.SelectedIndices.Count > 0 ? _apps.SelectedIndices[0] : -1;

    void FillApps(int select)
    {
        _apps.BeginUpdate();
        _apps.Items.Clear();
        foreach (var a in _appList) _apps.Items.Add(new ListViewItem([a.Name, a.Target]));
        if (select >= 0 && select < _apps.Items.Count) _apps.Items[select].Selected = true;
        _apps.EndUpdate();
        UpdateAppButtons();
    }

    void UpdateAppButtons()
    {
        int i = Selected;
        _addApp.Enabled = _appList.Count < Config.MaxApps;
        _editApp.Enabled = _removeApp.Enabled = i >= 0;
        _upApp.Enabled = i > 0;
        _downApp.Enabled = i >= 0 && i < _appList.Count - 1;
    }

    void EditApp(int index)
    {
        if (index < 0 && _appList.Count >= Config.MaxApps) return;
        using var d = new AppEditDialog(index >= 0 ? _appList[index] : null);
        if (d.ShowDialog(this) != DialogResult.OK || d.Result is null) return;
        if (index >= 0) _appList[index] = d.Result;
        else { _appList.Add(d.Result); index = _appList.Count - 1; }
        FillApps(index);
    }

    void MoveApp(int delta)
    {
        int i = Selected, j = i + delta;
        if (i < 0 || j < 0 || j >= _appList.Count) return;
        (_appList[i], _appList[j]) = (_appList[j], _appList[i]);
        FillApps(j);
    }

    // ---------- Printers ----------

    Control PrintersTab()
    {
        _region.Items.AddRange(["Global", "China"]);
        _printers.Columns.Add("Name", 130);
        _printers.Columns.Add("Type", 80);
        _printers.Columns.Add("Printer", 210);
        _printers.SelectedIndexChanged += (_, _) => UpdatePrinterButtons();
        _printers.DoubleClick += (_, _) => EditPrinter(SelectedPrinter);
        return Ui.Stack(
            Ui.Heading("Printers"),
            Ui.Hint($"Up to {Config.MaxPrinters} printers on DeskYolk's Printers page, in this order. " +
                    "Klipper printers get full control; DeskYolk talks to Moonraker directly over your network."),
            _printers,
            Ui.Row(_addPrinter, _editPrinter, _removePrinter),
            Ui.Row(_upPrinter, _downPrinter),
            Ui.Heading("Bambu Lab account"),
            _bambuStatus,
            Ui.Row(Ui.Text("Region"), _region),
            Ui.Row(_signIn),
            Ui.Hint("Bambu printers show status only (no camera), from your Bambu Lab account. They stay in cloud mode."),
            _bambuNote);
    }

    int SelectedPrinter => _printers.SelectedIndices.Count > 0 ? _printers.SelectedIndices[0] : -1;

    void FillPrinters(int select)
    {
        _printers.BeginUpdate();
        _printers.Items.Clear();
        foreach (var p in _printerList) _printers.Items.Add(new ListViewItem([p.Name, KindLabel(p.Kind), PrinterDetail(p)]));
        if (select >= 0 && select < _printers.Items.Count) _printers.Items[select].Selected = true;
        _printers.EndUpdate();
        UpdatePrinterButtons();
    }

    static string KindLabel(string kind) => kind switch
    {
        PrinterEntry.Klipper => "Klipper",
        PrinterEntry.Bambu => "Bambu Lab",
        PrinterEntry.OctoPrint => "OctoPrint",
        _ => kind,
    };

    string PrinterDetail(PrinterEntry p) => p.Kind switch
    {
        PrinterEntry.Klipper => p.Url ?? "",
        PrinterEntry.Bambu => _bambuDevices.FirstOrDefault(d => d.Serial == p.Serial) is { } d ? $"{d.Name} ({d.Model})" : p.Serial ?? "",
        _ => "",
    };

    void UpdatePrinterButtons()
    {
        int i = SelectedPrinter;
        _addPrinter.Enabled = _printerList.Count < Config.MaxPrinters;
        _editPrinter.Enabled = _removePrinter.Enabled = i >= 0;
        _upPrinter.Enabled = i > 0;
        _downPrinter.Enabled = i >= 0 && i < _printerList.Count - 1;
    }

    void EditPrinter(int index)
    {
        if (index < 0 && _printerList.Count >= Config.MaxPrinters) return;
        using var d = new PrinterEditDialog(index >= 0 ? _printerList[index].Clone() : null, _app.Http,
            _app.Bambu.Tokens is not null, _bambuDevices);
        if (d.ShowDialog(this) != DialogResult.OK || d.Result is null) return;
        if (index >= 0) _printerList[index] = d.Result;
        else { _printerList.Add(d.Result); index = _printerList.Count - 1; }
        FillPrinters(index);
    }

    void MovePrinter(int delta)
    {
        int i = SelectedPrinter, j = i + delta;
        if (i < 0 || j < 0 || j >= _printerList.Count) return;
        (_printerList[i], _printerList[j]) = (_printerList[j], _printerList[i]);
        FillPrinters(j);
    }

    async Task RefreshPrintersAsync()
    {
        var signedIn = _app.Bambu.Tokens is not null;
        _bambuStatus.Text = signedIn ? "Signed in." : "Not signed in.";
        _signIn.Text = signedIn ? "Sign Out" : "Sign In…";
        _region.Enabled = !signedIn;
        _bambuDevices = [];
        if (!signedIn)
        {
            _bambuNote.Text = "";
            if (!IsDisposed) FillPrinters(SelectedPrinter);
            return;
        }
        IReadOnlyList<BambuDevice> devices;
        try { devices = await _app.Bambu.DevicesAsync(); }
        catch (Exception) { devices = []; }
        if (IsDisposed) return;
        _bambuDevices = devices;
        FillPrinters(SelectedPrinter);
        if (devices.Count == 0) Ui.Report(_bambuNote, false, "No printers found on this Bambu Lab account.");
        else _bambuNote.Text = "";
    }

    async Task SignInOrOutAsync()
    {
        if (_app.Bambu.Tokens is not null)
        {
            if (MessageBox.Show(this, "Sign out of Bambu Lab? DeskYolk will stop showing your Bambu printers' status.",
                    "Sign Out", MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                return;
            _app.Bambu.SignOut();
            await _app.SettingsSavedAsync(addressChanged: false);
        }
        else
        {
            _app.UseBambuRegion(_region.SelectedIndex == 1 ? "china" : "global");
            using var d = new BambuSignInDialog(_app.Bambu);
            d.ShowDialog(this);
            _app.BambuSignedIn();
        }
        await RefreshPrintersAsync();
    }

    // ---------- Home ----------

    Control HomeTab()
    {
        _units.Items.AddRange(["Celsius (°C)", "Fahrenheit (°F)"]);
        foreach (var c in _homeActions)
        {
            c.Items.AddRange(Config.PcActions.Select(a => (object)a.Label).ToArray());
            c.SelectedIndexChanged += (_, _) => _homeStatus.Text = "";
        }
        var check = Ui.Button("Check", async (s, _) => await CheckCityAsync((Button)s!));
        var mac = WakeMac.Find();
        return Ui.Stack(
            Ui.Heading("Weather"),
            Ui.Text("City"), Ui.Row(_city, check),
            Ui.Row(Ui.Text("Units"), _units),
            Ui.Hint("Shown on DeskYolk's Home page. Only the city name goes to Open-Meteo, a free weather service. " +
                    "If the wrong place shows, add its region or country code, like London, CA."),
            _cityStatus,
            Ui.Heading("Quick actions"),
            Ui.Hint("The three buttons on DeskYolk's Home page. All six are on its Apps page, under your apps."),
            Ui.Row(_homeActions),
            _homeStatus,
            Ui.Heading("Wake this PC"),
            Ui.Text(mac is null ? "No connected network card found." : $"DeskYolk wakes this PC through network card {mac}."),
            Ui.Hint("DeskYolk's Wake PC button needs DeskYolk on Wi-Fi and Wake-on-LAN turned on in this PC's BIOS and in the " +
                    "network adapter's Power Management settings. It works best when the PC is wired, not on Wi-Fi."));
    }

    async Task CheckCityAsync(Button b)
    {
        var city = _city.Text.Trim();
        if (city.Length == 0) { Ui.Report(_cityStatus, false, "Enter a city first."); return; }
        b.Enabled = false;
        _cityStatus.ForeColor = Theme.SecondaryText;
        _cityStatus.Text = "Checking…";
        var probe = new WeatherService(_app.Http, new Config { City = city, Fahrenheit = _units.SelectedIndex == 1 }, TimeProvider.System);
        bool ok;
        try { ok = await probe.RefreshAsync(CancellationToken.None); }
        catch (Exception) { ok = false; }
        if (IsDisposed) return;
        b.Enabled = true;
        if (probe.Current is { } wx)
            Ui.Report(_cityStatus, true, $"Found {wx.Place}: {wx.Temp:0}°{(_units.SelectedIndex == 1 ? "F" : "C")}, {KindText(wx.Kind)}.");
        else
            Ui.Report(_cityStatus, false, ok ? "Couldn't find that city. Check the spelling." :
                "Couldn't find that city, or couldn't reach the weather service. Check the spelling and your internet connection.");
    }

    static string KindText(string kind) => kind switch
    {
        "clear" => "clear",
        "partly" => "partly cloudy",
        "fog" => "foggy",
        "drizzle" => "drizzle",
        "rain" => "rain",
        "snow" => "snow",
        "storm" => "thunderstorms",
        _ => "cloudy",
    };

    // ---------- Display ----------

    Control DisplayTab()
    {
        _brightness.ValueChanged += (_, _) => _brightnessValue.Text = $"{_brightness.Value * 100 / 255}%";
        foreach (var c in DimChoices) _dim.Items.Add(c.Label);
        return Ui.Stack(
            Ui.Heading("Brightness"),
            Ui.Row(_brightness, _brightnessValue),
            Ui.Heading("Dim when idle"),
            _dim,
            Ui.Hint("DeskYolk dims its screen when nobody has touched it for this long, and wakes at a touch."));
    }

    // ---------- load / save ----------

    void LoadValues()
    {
        UpdateBoard();
        _address.Text = _config.ManualAddress ?? "";
        FillApps(-1);
        FillPrinters(-1);
        _region.SelectedIndex = string.Equals(_config.BambuRegion, "china", StringComparison.OrdinalIgnoreCase) ? 1 : 0;
        _city.Text = _config.City;
        _units.SelectedIndex = _config.Fahrenheit ? 1 : 0;
        for (int i = 0; i < 3; i++)
            _homeActions[i].SelectedIndex = Math.Max(0, Config.PcActions.ToList().FindIndex(a => a.Id == _config.HomeActions[i]));
        _brightness.Value = Math.Clamp((int)_config.Brightness, _brightness.Minimum, _brightness.Maximum);
        _brightnessValue.Text = $"{_brightness.Value * 100 / 255}%";
        int dim = Array.FindIndex(DimChoices, c => c.Seconds == _config.IdleDimS);
        if (dim < 0)
        {
            _dim.Items.Add($"After {_config.IdleDimS} seconds");
            dim = _dim.Items.Count - 1;
        }
        _dim.SelectedIndex = dim;
    }

    bool Save()
    {
        var home = _homeActions.Select(c => Config.PcActions[Math.Max(0, c.SelectedIndex)].Id).ToList();
        if (home.Distinct().Count() != 3)
        {
            Ui.Report(_homeStatus, false, "Pick three different quick actions.");
            return false;
        }
        var city = _city.Text.Trim();
        bool fahrenheit = _units.SelectedIndex == 1;
        bool weatherChanged = city != _config.City || fahrenheit != _config.Fahrenheit;
        var address = _address.Text.Trim();
        bool addressChanged = !string.Equals(address, _config.ManualAddress ?? "", StringComparison.OrdinalIgnoreCase);

        _config.ManualAddress = address.Length > 0 ? address : null;
        _config.Apps = _appList.ToList();
        _config.Printers = _printerList.Select(p => p.Clone()).ToList();
        _config.City = city;
        _config.Fahrenheit = fahrenheit;
        _config.HomeActions = home;
        if (weatherChanged) _app.WeatherSettingsChanged();
        _config.Brightness = (byte)_brightness.Value;
        if (_dim.SelectedIndex >= 0 && _dim.SelectedIndex < DimChoices.Length) _config.IdleDimS = DimChoices[_dim.SelectedIndex].Seconds;

        _ = _app.SettingsSavedAsync(addressChanged);
        return true;
    }
}
