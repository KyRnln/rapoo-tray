using System;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using BatteryMonitor.Models;
using BatteryMonitor.Services;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Graphics;
using Windows.UI;

namespace BatteryMonitor.Views;

public sealed partial class F2SettingsWindow : Window
{
    private static readonly int[] LodOptions = Enumerable.Range(7, 11).ToArray();
    private static readonly int[] SensorOptions = [0, 2];
    // A newly opened window must wait for the previous window's pending writes.
    private static readonly object DeviceAccess = new();
    private readonly F2BindingsEditor _bindings;
    private DeviceModel? _device;
    private F2Device.Settings? _settings;
    private F2Performance? _draft;
    private CancellationTokenSource? _operation;
    private bool _online;
    private bool _loading;
    private bool _closed;
    private bool _refreshPending;

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr window);

    public F2SettingsWindow(DeviceModel device)
    {
        InitializeComponent();
        SystemBackdrop = new MicaBackdrop();
        var icon = Path.Combine(AppContext.BaseDirectory, "res", "app.ico");
        if (File.Exists(icon)) AppWindow.SetIcon(icon);
        var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Nearest).WorkArea;
        double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
        int width = Math.Min(area.Width, (int)Math.Round(914 * scale));
        int height = Math.Min(area.Height, (int)Math.Round(816 * scale));
        AppWindow.MoveAndResize(new RectInt32(area.X + (area.Width - width) / 2,
            area.Y + (area.Height - height) / 2, width, height));

        _bindings = new F2BindingsEditor(ApplyBindings);
        BindingsPage.Children.Add(_bindings);
        Tabs.SelectedItem = Tabs.Items[0];
        Tabs.SelectionChanged += (_, _) =>
        {
            ShowPage();
            Scroller.ChangeView(null, 0, null, true);
        };
        Profile.ItemsSource = Enumerable.Range(1, 4).Select(i => $"板载配置 {i}").ToArray();
        Profile.SelectionChanged += (_, _) => UpdateApplyButtons();
        Radio.SelectionChanged += (_, _) => UpdateApplyButtons();
        StageCount.ItemsSource = Enumerable.Range(1, F2Performance.MaxStages).Select(i => $"共 {i} 档").ToArray();
        StageCount.SelectionChanged += (_, _) => ChangeStageCount();
        CurrentStage.SelectionChanged += (_, _) => ChangeStage();
        StageColor.ColorChanged += (_, _) => ShowColor();
        LinkAxes.Click += (_, _) => SyncAxes();
        DpiX.ValueChanged += (_, _) => SyncAxes();
        AngleEnabled.Toggled += (_, _) => AngleDegrees.IsEnabled = AngleEnabled.IsOn;
        foreach (int dpi in new[] { 400, 800, 1600, 3200, 6400 })
        {
            var button = new Button { Content = dpi.ToString(), MinWidth = 62 };
            ToolTipService.SetToolTip(button, $"双轴设为 {dpi} DPI");
            button.Click += (_, _) => DpiX.Value = DpiY.Value = dpi;
            Presets.Children.Add(button);
        }
        Polling.ItemsSource = F2Performance.PollingRates.Select(hz => $"{hz} Hz").ToArray();
        Lod.ItemsSource = LodOptions.Select(v => $"{v / 10.0:0.0} mm").ToArray();
        Sleep.ItemsSource = F2Performance.SleepTimes.Select(v => v < 60 ? $"{v} 秒" : $"{v / 60} 分钟").ToArray();
        Debounce.ItemsSource = F2Performance.DebounceTimes.Select(v => $"{v} ms").ToArray();
        SensorMode.ItemsSource = new[] { "基础模式", "超神狂飙竞技" };
        Closed += (_, _) =>
        {
            _closed = true;
            _operation?.Cancel();
        };
        UpdateDevice(device);
    }

    internal void UpdateDevice(DeviceModel? device)
    {
        if (_closed) return;
        bool changed = !string.Equals(_device?.Id, device?.Id, StringComparison.OrdinalIgnoreCase) ||
            _device?.IsWired != device?.IsWired;
        bool connectionChanged = _device?.IsConnected != device?.IsConnected;
        _device = device;
        if (changed || connectionChanged) _online = device?.IsConnected == true;
        if (device != null)
        {
            Title = $"{device.ModelName} · 设备设置";
            DeviceName.Text = device.ModelName;
        }
        if (!changed)
        {
            // A sleeping mouse still has the same receiver. Keep edits and any pairing in progress.
            ShowConnection();
            if (connectionChanged)
            {
                ShowPage();
                if (_online && _operation == null && _settings?.Performance == null) _ = RefreshAsync();
            }
            return;
        }
        _settings = null;
        _draft = null;
        MouseImage.Source = null;
        ShowConnection();
        _operation?.Cancel();
        _refreshPending = device != null && _operation != null;
        if (device == null)
        {
            StatusText.Text = "等待鼠标或接收器重新连接。";
            ShowPage();
        }
        else if (!_refreshPending) _ = RefreshAsync();
    }

    private void ShowConnection()
    {
        if (_device == null)
        {
            Connection.Text = "设备已断开";
            return;
        }
        string battery = _device.HasBattery ? $"  ·  电量 {_device.Battery}%" : "";
        string charging = _device.IsCharging ? "  ·  充电中" : "";
        string profile = _settings?.Profile is int slot ? $"  ·  板载配置 {slot + 1}" : "";
        Connection.Text = _online ? $"{_device.ConnType}{battery}{charging}{profile}" :
            _device.IsWired ? "鼠标离线" : "接收器已连接  ·  鼠标离线";
    }

    private static Visibility ShowVisibility(bool show) => show ? Visibility.Visible : Visibility.Collapsed;

    private void ShowPage()
    {
        int page = Tabs.Items.IndexOf(Tabs.SelectedItem);
        PerformancePage.Visibility = ShowVisibility(page == 0);
        BindingsPage.Visibility = ShowVisibility(page == 1);
        DevicePage.Visibility = ShowVisibility(page == 2);
        bool available = page switch
        {
            0 => _settings?.Performance != null,
            1 => _settings?.Bindings != null,
            _ => _settings != null
        };
        Editor.Visibility = ShowVisibility(available);
        Unavailable.Visibility = ShowVisibility(!available);
        Unavailable.Text = _device == null ? "请连接蜻蜓 F2 TURBO+ 或接收器。" :
            _operation != null ? "正在读取鼠标设置…" : _settings == null ? "请刷新以重新读取设备。" : "请唤醒鼠标后刷新。";
        Editor.IsEnabled = _operation == null;
        ApplyPerformance.Visibility = ShowVisibility(available && page == 0);
        ApplyPerformance.IsEnabled = _operation == null;
        ApplyBindings.Visibility = ShowVisibility(available && page == 1);
        ApplyBindings.IsEnabled = _operation == null && _bindings.CanApply;
        ResetButton.IsEnabled = _online && _settings?.Performance != null;
        RefreshButton.IsEnabled = _operation == null && _device != null;
        Progress.Visibility = ShowVisibility(_operation != null);
        Progress.IsIndeterminate = _operation != null;
    }

    private async Task RunAsync<T>(string message, Func<F2Device, T> work, Action<T> complete, string success)
    {
        if (_closed || _operation != null || _device == null) return;
        using var operation = new CancellationTokenSource();
        _operation = operation;
        StatusText.Text = message;
        ShowPage();
        try
        {
            var device = new F2Device(_device.Id, operation.Token);
            var result = await Task.Run(() =>
            {
                lock (DeviceAccess)
                {
                    operation.Token.ThrowIfCancellationRequested();
                    return work(device);
                }
            }, operation.Token);
            if (operation.IsCancellationRequested) return;
            _online = result is not F2Device.Settings { Performance: null };
            complete(result);
            ShowConnection();
            // Clicking a sleeping mouse can wake it before the next battery poll.
            if (_device?.IsConnected != _online) NativeCore.RapooCore_Refresh();
            StatusText.Text = success;
        }
        catch (OperationCanceledException) when (operation.IsCancellationRequested) { }
        catch (Exception ex)
        {
            if (operation.IsCancellationRequested) return;
            AppLog.Warn("F2", ex.Message);
            StatusText.Text = ex is InvalidOperationException ? ex.Message : "操作失败，请检查连接并刷新。";
        }
        finally
        {
            _operation = null;
            if (!_closed)
            {
                ShowPage();
                if (_refreshPending)
                {
                    _refreshPending = false;
                    _ = RefreshAsync();
                }
            }
        }
    }

    private Task RefreshAsync()
    {
        bool wired = _device?.IsWired == true;
        return RunAsync("正在读取设备…", device => device.ReadSettings(wired), LoadSettings, "已读取设备设置。");
    }

    private async void OnRefresh(object sender, RoutedEventArgs args)
    {
        NativeCore.RapooCore_Refresh();
        await RefreshAsync();
    }

    private void LoadSettings(F2Device.Settings settings)
    {
        _settings = settings;
        MouseImage.Source = new BitmapImage(new Uri($"ms-appx:///res/f2-{settings.Model.Mid}.png"));
        Identity.Text = $"蜻蜓 F2 TURBO+  ·  MID {settings.Model.Mid}  ·  {_device?.ConnType}";
        Versions.Text = $"鼠标固件  {settings.Version ?? "暂不可用"}";
        if (_device?.IsWired == false) Versions.Text += $"     接收器固件  {settings.ReceiverVersion ?? "暂不可用"}";
        Profile.SelectedIndex = settings.Profile ?? -1;
        Profile.IsEnabled = settings.Profile.HasValue;
        RadioRow.Visibility = ShowVisibility(_device?.IsWired == false);
        PairButton.Visibility = ShowVisibility(_device?.IsWired == false && settings.Model.Type == 5);
        Radio.SelectedIndex = settings.Radio ?? -1;
        Radio.IsEnabled = settings.Radio.HasValue;
        UpdateApplyButtons();
        if (settings.Performance != null) LoadPerformance(settings.Performance);
        if (settings.Bindings != null) _bindings.Load(settings.Bindings);
    }

    private void UpdateApplyButtons()
    {
        ApplyProfile.IsEnabled = _settings?.Profile is int profile && Profile.SelectedIndex >= 0 && Profile.SelectedIndex != profile;
        ApplyRadio.IsEnabled = _settings?.Radio is int radio && Radio.SelectedIndex >= 0 && Radio.SelectedIndex != radio;
    }

    private static void Choose(ComboBox box, int[] choices, int? value)
    {
        box.SelectedIndex = value is int number ? Array.IndexOf(choices, number) : -1;
        box.IsEnabled = box.SelectedIndex >= 0;
    }

    private static int? Selected(ComboBox box, int[] choices) => box.SelectedIndex >= 0 ? choices[box.SelectedIndex] : null;

    private static void SetFlag(ToggleSwitch toggle, bool? value)
    {
        toggle.IsEnabled = value.HasValue;
        toggle.IsOn = value == true;
        toggle.OffContent = value.HasValue ? "关闭" : "暂不可用";
    }

    private static bool? Flag(ToggleSwitch toggle) => toggle.IsEnabled ? toggle.IsOn : null;

    private void LoadPerformance(F2Performance value)
    {
        _loading = true;
        _draft = value.Copy();
        StageCount.SelectedIndex = value.StageCount - 1;
        FillStages(value);
        Choose(Polling, F2Performance.PollingRates, value.PollingHz);
        Choose(Lod, LodOptions, value.LodTenths);
        Choose(Sleep, F2Performance.SleepTimes, value.SleepSeconds);
        Choose(Debounce, F2Performance.DebounceTimes, value.DebounceMs);
        Choose(SensorMode, SensorOptions, value.SensorMode);
        WheelDebounce.IsEnabled = value.WheelDebounceMs.HasValue;
        WheelDebounce.Value = value.WheelDebounceMs ?? double.NaN;
        SetFlag(MotionSync, value.MotionSync);
        SetFlag(AngleSnap, value.AngleSnap);
        SetFlag(RippleControl, value.RippleControl);
        SetFlag(Fps20K, value.Fps20K);
        SetFlag(AngleEnabled, value.AngleEnabled);
        AngleDegrees.Value = value.AngleDegrees ?? double.NaN;
        AngleDegrees.IsEnabled = value.AngleEnabled == true;
        _loading = false;
    }

    private void FillStages(F2Performance draft)
    {
        CurrentStage.ItemsSource = Enumerable.Range(1, draft.StageCount).Select(i => $"当前第 {i} 档").ToArray();
        CurrentStage.SelectedIndex = draft.CurrentStage;
        ShowStage(draft);
    }

    private void ShowStage(F2Performance draft)
    {
        int index = draft.CurrentStage;
        DpiX.Value = draft.DpiX[index];
        DpiY.Value = draft.DpiY[index];
        LinkAxes.IsChecked = DpiX.Value == DpiY.Value;
        DpiY.IsEnabled = LinkAxes.IsChecked != true;
        ChooseColor.IsEnabled = draft.Colors[index].HasValue;
        if (draft.Colors[index] is int rgb)
        {
            StageColor.Color = Color.FromArgb(255, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);
            ShowColor();
        }
        else
        {
            ColorValue.Text = "暂不可用";
            Swatch.Background = null;
        }
    }

    private void ShowColor()
    {
        var color = StageColor.Color;
        ColorValue.Text = $"#{color.R:X2}{color.G:X2}{color.B:X2}";
        Swatch.Background = new SolidColorBrush(color);
    }

    private void SyncAxes()
    {
        if (_loading) return;
        DpiY.IsEnabled = LinkAxes.IsChecked != true;
        if (LinkAxes.IsChecked == true) DpiY.Value = DpiX.Value;
    }

    private static int Number(NumberBox box)
    {
        if (!double.IsFinite(box.Value) || box.Value != Math.Truncate(box.Value))
            throw new InvalidOperationException($"{box.Header} 需要填写整数。");
        return (int)box.Value;
    }

    private void SaveStage(F2Performance draft)
    {
        int index = draft.CurrentStage;
        int x = Number(DpiX);
        int y = Number(DpiY);
        if (!F2Performance.IsValidDpi(x) || !F2Performance.IsValidDpi(y) ||
            (x != draft.DpiX[index] && x > 40000 && x % 2 != 0) ||
            (y != draft.DpiY[index] && y > 40000 && y % 2 != 0))
            throw new InvalidOperationException("DPI 应为 1 到 50000 之间的整数，超过 40000 时请使用偶数。");
        draft.DpiX[index] = x;
        draft.DpiY[index] = y;
        if (draft.Colors[index].HasValue)
        {
            var color = StageColor.Color;
            draft.Colors[index] = (color.R << 16) | (color.G << 8) | color.B;
        }
    }

    private void ChangeStageCount()
    {
        if (_loading || _draft == null || StageCount.SelectedIndex < 0) return;
        _loading = true;
        try
        {
            SaveStage(_draft);
            _draft.StageCount = StageCount.SelectedIndex + 1;
            _draft.CurrentStage = Math.Min(_draft.CurrentStage, _draft.StageCount - 1);
            FillStages(_draft);
        }
        catch (InvalidOperationException ex)
        {
            StageCount.SelectedIndex = _draft.StageCount - 1;
            StatusText.Text = ex.Message;
        }
        finally { _loading = false; }
    }

    private void ChangeStage()
    {
        if (_loading || _draft == null || CurrentStage.SelectedIndex < 0) return;
        _loading = true;
        try
        {
            SaveStage(_draft);
            _draft.CurrentStage = CurrentStage.SelectedIndex;
            ShowStage(_draft);
        }
        catch (InvalidOperationException ex)
        {
            CurrentStage.SelectedIndex = _draft.CurrentStage;
            StatusText.Text = ex.Message;
        }
        finally { _loading = false; }
    }

    private F2Performance Requested(F2Performance draft)
    {
        var next = draft.Copy();
        SaveStage(next);
        next.PollingHz = Selected(Polling, F2Performance.PollingRates);
        next.LodTenths = Selected(Lod, LodOptions);
        next.SleepSeconds = Selected(Sleep, F2Performance.SleepTimes);
        next.SensorMode = Selected(SensorMode, SensorOptions);
        next.DebounceMs = Selected(Debounce, F2Performance.DebounceTimes);
        if (next.WheelDebounceMs.HasValue) next.WheelDebounceMs = Number(WheelDebounce);
        next.AngleEnabled = Flag(AngleEnabled);
        if (next.AngleEnabled == true) next.AngleDegrees = Number(AngleDegrees);
        next.MotionSync = Flag(MotionSync);
        next.AngleSnap = Flag(AngleSnap);
        next.RippleControl = Flag(RippleControl);
        next.Fps20K = Flag(Fps20K);
        return next;
    }

    private async void OnApplyPerformance(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        if (previous?.Performance == null || _draft == null) return;
        F2Performance next;
        try { next = Requested(_draft); }
        catch (InvalidOperationException ex)
        {
            StatusText.Text = ex.Message;
            return;
        }
        await RunAsync("正在应用性能设置…", device =>
        {
            device.Check(previous);
            next.Apply(device, previous.Performance);
            NativeCore.RapooCore_Refresh();
            var actual = F2Performance.Read(device);
            device.CheckProfile();
            return actual;
        }, actual =>
        {
            _settings = previous with { Performance = actual };
            LoadPerformance(actual);
        }, "已应用性能设置。");
    }

    private async void OnApplyBindings(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        if (previous?.Bindings == null || !_bindings.CanApply) return;
        var next = _bindings.Snapshot();
        await RunAsync("正在应用按键设置…", device =>
        {
            device.Check(previous);
            next.Apply(device, previous.Bindings);
            var actual = F2Bindings.Read(device);
            device.CheckProfile();
            return actual;
        }, actual =>
        {
            _settings = previous with { Bindings = actual };
            _bindings.Load(actual);
        }, "已应用按键设置。");
    }

    private async void OnApplyProfile(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        int slot = Profile.SelectedIndex;
        if (previous?.Profile == null || slot < 0 || slot == previous.Profile) return;
        bool wired = _device?.IsWired == true;
        await RunAsync("正在切换板载配置…", device =>
        {
            device.Check(previous);
            device.SetProfile(slot);
            NativeCore.RapooCore_Refresh();
            return device.ReadSettings(wired);
        }, LoadSettings, $"已切换到板载配置 {slot + 1}。");
    }

    private async void OnApplyRadio(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        int value = Radio.SelectedIndex;
        if (previous?.Radio == null || value < 0 || value == previous.Radio || _device?.IsWired != false) return;
        await RunAsync("正在应用无线射频策略…", device =>
        {
            device.Check(previous);
            device.SetRadio(value);
            return value;
        }, actual =>
        {
            _settings = previous with { Radio = actual };
            UpdateApplyButtons();
        }, "已应用无线射频策略。");
    }

    private async void OnPair(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        if (previous?.Model.Type != 5 || _device?.IsWired != false) return;
        var dialog = new ContentDialog
        {
            XamlRoot = Root.XamlRoot,
            Title = "配对 F2 TURBO+ 接收器？",
            Content = "仅保留要配对的接收器，拔下鼠标数据线，将开关拨至 2.4G。开始后，请在 20 秒内同时长按鼠标左键、中键和右键，直到指示灯闪烁。",
            PrimaryButtonText = "开始配对",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Close
        };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || previous != _settings) return;
        await RunAsync("正在配对，请同时长按左键、中键和右键，直到指示灯闪烁…", device =>
        {
            device.Pair(previous.Model);
            NativeCore.RapooCore_Refresh();
            return device.ReadSettings(wired: false);
        }, LoadSettings, "接收器已确认配对。");
    }

    private async void OnRestoreDefaults(object sender, RoutedEventArgs args)
    {
        var previous = _settings;
        if (previous?.Performance == null) return;
        var dialog = new ContentDialog
        {
            XamlRoot = Root.XamlRoot,
            Title = "恢复鼠标默认设置？",
            Content = "鼠标上的自定义设置将被覆盖。",
            PrimaryButtonText = "恢复默认设置",
            CloseButtonText = "取消",
            DefaultButton = ContentDialogButton.Close
        };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary || previous != _settings) return;
        bool wired = _device?.IsWired == true;
        await RunAsync("正在恢复默认设置…", device =>
        {
            device.Check(previous);
            device.RestoreDefaults();
            NativeCore.RapooCore_Refresh();
            return device.ReadSettings(wired);
        }, LoadSettings, "已恢复鼠标默认设置。");
    }
}
