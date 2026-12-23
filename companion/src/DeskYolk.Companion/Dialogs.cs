using DeskYolk.Core;
using DeskYolk.Core.Bambu;

namespace DeskYolk.Companion;

/// <summary>"Enter the 6-digit code shown on DeskYolk."</summary>
sealed class PairDialog : Form
{
    readonly TextBox _code = Ui.Field(120, "123456");
    readonly Label _status = Ui.Status();
    readonly Button _pair;

    public PairDialog(Func<int, Task<bool>> pair)
    {
        Ui.SetupDialog(this, "Pair with DeskYolk");
        TopMost = true;
        ShowInTaskbar = true;
        StartPosition = FormStartPosition.CenterScreen;
        _code.MaxLength = 7;
        _code.Font = new Font(Font.FontFamily, 14f);
        _pair = Ui.Button("Pair");
        var cancel = Ui.Button("Cancel");
        cancel.DialogResult = DialogResult.Cancel;
        AcceptButton = _pair;
        CancelButton = cancel;
        _pair.Click += async (_, _) =>
        {
            var digits = new string(_code.Text.Where(char.IsDigit).ToArray());
            if (digits.Length != 6) { Ui.Report(_status, false, "The code has 6 digits."); return; }
            _pair.Enabled = false;
            _status.Text = "Pairing…";
            _status.ForeColor = Theme.SecondaryText;
            bool ok = await pair(int.Parse(digits));
            _pair.Enabled = true;
            if (ok) { DialogResult = DialogResult.OK; Close(); }
            else Ui.Report(_status, false, "That code didn't work. Check the code on DeskYolk's screen and try again.");
        };
        Controls.Add(Ui.Stack(
            Ui.Text("Enter the 6-digit code shown on DeskYolk."),
            _code, _status,
            Ui.Row(_pair, cancel)));
    }
}

/// <summary>Adds or edits one launcher button.</summary>
sealed class AppEditDialog : Form
{
    readonly TextBox _name = Ui.Field(300, "Spotify");
    readonly TextBox _target = Ui.Field(300, @"spotify:  or  C:\Program Files\App\app.exe");
    readonly TextBox _args = Ui.Field(300);
    readonly TextBox _icon = Ui.Field(300, "Optional");
    readonly Label _status = Ui.Status();

    public AppEntry? Result { get; private set; }

    public AppEditDialog(AppEntry? app)
    {
        Ui.SetupDialog(this, app is null ? "Add App" : "Edit App");
        _name.Text = app?.Name ?? "";
        _target.Text = app?.Target ?? "";
        _args.Text = app?.Args ?? "";
        _icon.Text = app?.IconPath ?? "";
        _name.MaxLength = 24;

        var browse = Ui.Button("Browse…", (_, _) =>
        {
            using var d = new OpenFileDialog { Filter = "Programs and shortcuts|*.exe;*.lnk|All files|*.*" };
            if (d.ShowDialog(this) != DialogResult.OK) return;
            _target.Text = d.FileName;
            if (_name.Text.Length == 0) _name.Text = Path.GetFileNameWithoutExtension(d.FileName);
        });
        var browseIcon = Ui.Button("Browse…", (_, _) =>
        {
            using var d = new OpenFileDialog { Filter = "Images and programs|*.png;*.ico;*.jpg;*.bmp;*.exe|All files|*.*" };
            if (d.ShowDialog(this) == DialogResult.OK) _icon.Text = d.FileName;
        });
        var ok = Ui.Button("OK", (_, _) =>
        {
            if (_name.Text.Trim().Length == 0) { Ui.Report(_status, false, "Give the button a name."); return; }
            if (_target.Text.Trim().Length == 0) { Ui.Report(_status, false, "Choose a program or enter a link."); return; }
            Result = new AppEntry(_name.Text.Trim(), _target.Text.Trim(),
                _args.Text.Trim() is { Length: > 0 } a ? a : null,
                _icon.Text.Trim() is { Length: > 0 } i ? i : null);
            DialogResult = DialogResult.OK;
            Close();
        });
        var cancel = Ui.Button("Cancel");
        cancel.DialogResult = DialogResult.Cancel;
        AcceptButton = ok;
        CancelButton = cancel;

        Controls.Add(Ui.Stack(
            Ui.Text("Name"), _name,
            Ui.Text("Program or link"), Ui.Row(_target, browse),
            Ui.Hint("A program, or a link such as spotify:, whatsapp: or https://mail.google.com/"),
            Ui.Text("Arguments (optional)"), _args,
            Ui.Text("Icon (optional)"), Ui.Row(_icon, browseIcon),
            Ui.Hint("Leave empty to use the program's own icon."),
            _status,
            Ui.Row(ok, cancel)));
    }
}

/// <summary>Bambu sign-in: email + password, then an emailed code or an authenticator code if Bambu asks.</summary>
sealed class BambuSignInDialog : Form
{
    readonly BambuAuth _auth;
    readonly TextBox _email = Ui.Field(300, "name@example.com");
    readonly TextBox _password = Ui.Field(300);
    readonly TextBox _code = Ui.Field(140, "123456");
    readonly Label _codeLabel = Ui.Text("");
    readonly FlowLayoutPanel _codeRow;
    readonly Label _status = Ui.Status();
    readonly Button _go;
    string? _tfaKey;
    bool _awaitingEmailCode;

    public BambuSignInDialog(BambuAuth auth)
    {
        _auth = auth;
        Ui.SetupDialog(this, "Sign In to Bambu Lab");
        _password.UseSystemPasswordChar = true;
        _go = Ui.Button("Sign In");
        var cancel = Ui.Button("Cancel");
        cancel.DialogResult = DialogResult.Cancel;
        AcceptButton = _go;
        CancelButton = cancel;
        _codeRow = Ui.Stack(_codeLabel, _code);
        _codeRow.Padding = Padding.Empty;
        _codeRow.Dock = DockStyle.None;
        _codeRow.Visible = false;
        _go.Click += async (_, _) => await GoAsync();

        Controls.Add(Ui.Stack(
            Ui.Text("Email"), _email,
            Ui.Text("Password"), _password,
            Ui.Hint("Your password is sent to Bambu Lab once and never saved. DeskYolk keeps only the sign-in token, encrypted for your Windows account."),
            _codeRow, _status,
            Ui.Row(_go, cancel)));
    }

    async Task GoAsync()
    {
        _go.Enabled = false;
        _status.ForeColor = Theme.SecondaryText;
        _status.Text = "Signing in…";
        LoginStep step;
        if (_tfaKey is not null) step = await _auth.SubmitTotpAsync(_tfaKey, _code.Text);
        else if (_awaitingEmailCode) step = await _auth.SubmitCodeAsync(_email.Text.Trim(), _code.Text);
        else
        {
            if (_email.Text.Trim().Length == 0 || _password.Text.Length == 0)
            {
                _go.Enabled = true;
                Ui.Report(_status, false, "Enter your Bambu Lab email and password.");
                return;
            }
            step = await _auth.LoginAsync(_email.Text.Trim(), _password.Text);
        }
        _go.Enabled = true;
        switch (step)
        {
            case LoginStep.Done:
                _password.Clear();
                DialogResult = DialogResult.OK;
                Close();
                break;
            case LoginStep.NeedsEmailCode:
                _password.Clear();
                _awaitingEmailCode = true;
                ShowCode("Bambu emailed you a code. Enter it here.");
                break;
            case LoginStep.NeedsTotp t:
                _password.Clear();
                _tfaKey = t.TfaKey;
                ShowCode("Enter the code from your authenticator app.");
                break;
            case LoginStep.Failed f:
                Ui.Report(_status, false, f.Message);
                break;
        }
    }

    void ShowCode(string prompt)
    {
        _email.Enabled = _password.Enabled = false;
        _codeLabel.Text = prompt;
        _codeRow.Visible = true;
        _code.Clear();
        _code.Focus();
        _go.Text = "Continue";
        _status.Text = "";
    }
}

/// <summary>Adds or edits one printer: a Klipper printer by its Moonraker address, or a Bambu printer from the signed-in account.</summary>
sealed class PrinterEditDialog : Form
{
    static readonly string[] Kinds = [PrinterEntry.Klipper, PrinterEntry.Bambu];

    readonly PrinterEntry _entry;
    readonly HttpClient _http;
    readonly ComboBox _kind = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 200 };
    readonly TextBox _name = Ui.Field(300, "Voron 2.4");
    readonly TextBox _url = Ui.Field(300, "http://192.168.1.50:7125");
    readonly TextBox _key = Ui.Field(300, "Only if Moonraker requires one");
    readonly ComboBox _device = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 300 };
    readonly FlowLayoutPanel _klipper, _bambu;
    readonly Label _status = Ui.Status();

    sealed record DeviceChoice(string Serial, string Name, string Label);

    public PrinterEntry? Result { get; private set; }

    public PrinterEditDialog(PrinterEntry? entry, HttpClient http, bool bambuSignedIn, IReadOnlyList<BambuDevice> devices)
    {
        _entry = entry ?? new PrinterEntry();
        _http = http;
        Ui.SetupDialog(this, entry is null ? "Add Printer" : "Edit Printer");
        _kind.Items.AddRange(["Klipper (Moonraker)", "Bambu Lab"]);
        _name.MaxLength = Config.MaxPrinterName;
        _url.MaxLength = 95;
        _key.MaxLength = 63;
        _key.UseSystemPasswordChar = true;
        _name.Text = _entry.Name;
        _url.Text = _entry.Url ?? "";
        _key.Text = _entry.Key ?? "";

        _device.DisplayMember = nameof(DeviceChoice.Label);
        foreach (var d in devices)
            _device.Items.Add(new DeviceChoice(d.Serial, d.Name, $"{d.Name} ({d.Model}){(d.Online ? "" : " – offline")}"));
        if (_entry.Serial is { Length: > 0 } serial && !devices.Any(d => d.Serial == serial))
            _device.Items.Add(new DeviceChoice(serial, "", bambuSignedIn ? $"{serial} (not on this account)" : serial));
        _device.SelectedItem = _device.Items.Cast<DeviceChoice>().FirstOrDefault(d => d.Serial == _entry.Serial)
                               ?? (_device.Items.Count == 1 ? _device.Items[0] : null);
        _device.SelectedIndexChanged += (_, _) =>
        {
            if (_name.Text.Trim().Length == 0 && _device.SelectedItem is DeviceChoice { Name.Length: > 0 } c)
                _name.Text = c.Name.Length > Config.MaxPrinterName ? c.Name[..Config.MaxPrinterName] : c.Name;
        };

        var test = Ui.Button("Test", async (s, _) =>
        {
            var b = (Button)s!;
            b.Enabled = false;
            _status.ForeColor = Theme.SecondaryText;
            _status.Text = "Testing…";
            var r = await MoonrakerProbe.TestAsync(_http, _url.Text, _key.Text);
            if (IsDisposed) return;
            Ui.Report(_status, r.Ok, r.Message);
            b.Enabled = true;
        });
        _klipper = Ui.Stack(
            Ui.Text("Address"), Ui.Row(_url, test),
            Ui.Text("API key"), _key,
            Ui.Hint("DeskYolk talks to Moonraker directly over your network. The key is stored encrypted on this PC.", 380));
        _bambu = Ui.Stack(
            Ui.Text("Printer on your Bambu Lab account"), _device,
            Ui.Hint(bambuSignedIn
                ? "Status only (no camera)."
                : "Sign in to Bambu Lab under Bambu Lab account on the Printers tab first.", 380));
        foreach (var p in new[] { _klipper, _bambu })
        {
            p.Padding = Padding.Empty;
            p.Dock = DockStyle.None;
            p.AutoScroll = false;
        }
        _kind.SelectedIndexChanged += (_, _) => ShowKind();
        _kind.SelectedIndex = Math.Max(0, Array.IndexOf(Kinds, _entry.Kind));

        var ok = Ui.Button("OK", (_, _) => Accept());
        var cancel = Ui.Button("Cancel");
        cancel.DialogResult = DialogResult.Cancel;
        AcceptButton = ok;
        CancelButton = cancel;
        Controls.Add(Ui.Stack(
            Ui.Text("Type"), _kind,
            Ui.Text("Name on DeskYolk"), _name,
            _klipper, _bambu,
            _status,
            Ui.Row(ok, cancel)));
    }

    string Kind => Kinds[Math.Max(0, _kind.SelectedIndex)];

    void ShowKind()
    {
        _klipper.Visible = Kind == PrinterEntry.Klipper;
        _bambu.Visible = Kind == PrinterEntry.Bambu;
        _status.Text = "";
    }

    void Accept()
    {
        var name = _name.Text.Trim();
        if (name.Length == 0) { Ui.Report(_status, false, "Give the printer a name."); return; }
        var r = _entry.Clone();
        r.Kind = Kind;
        r.Name = name;
        if (Kind == PrinterEntry.Klipper)
        {
            var url = _url.Text.Trim();
            if (!(Uri.TryCreate(url, UriKind.Absolute, out var u) && u.Scheme is "http" or "https"))
            {
                Ui.Report(_status, false, "Enter the printer's address, like http://192.168.1.50:7125");
                return;
            }
            r.Url = url;
            r.Key = _key.Text.Trim() is { Length: > 0 } k ? k : null;
            r.Serial = null;
        }
        else
        {
            if (_device.SelectedItem is not DeviceChoice c) { Ui.Report(_status, false, "Pick a printer from your Bambu Lab account."); return; }
            r.Serial = c.Serial;
            r.Url = r.Key = null;
        }
        Result = r;
        DialogResult = DialogResult.OK;
        Close();
    }
}
