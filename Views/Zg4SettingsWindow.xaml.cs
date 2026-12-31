using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using BatteryMonitor.Models;
using BatteryMonitor.Services;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;
using Windows.UI;

namespace BatteryMonitor.Views
{
    public sealed partial class Zg4SettingsWindow : Window
    {
        private static readonly int[] TimerMinutes = [ushort.MaxValue, 5, 10, 15, 30, 60];
        private readonly Zg4Equalizer _equalizer = new();
        private readonly string _id;
        private DeviceModel? _device;
        private Zg4Device.Settings? _settings;
        private CancellationTokenSource? _operation;
        private bool _busy => _operation != null;
        private bool _closed;

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr window);

        public Zg4SettingsWindow(DeviceModel device)
        {
            InitializeComponent();
            _id = device.Id;
            SystemBackdrop = new MicaBackdrop();
            var icon = Path.Combine(AppContext.BaseDirectory, "res", "app.ico");
            if (File.Exists(icon)) AppWindow.SetIcon(icon);
            var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Nearest).WorkArea;
            double scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
            int width = Math.Min(area.Width, (int)Math.Round(914 * scale));
            int height = Math.Min(area.Height, (int)Math.Round(720 * scale));
            AppWindow.MoveAndResize(new RectInt32(area.X + (area.Width - width) / 2,
                area.Y + (area.Height - height) / 2, width, height));

            EqPage.Children.Add(_equalizer);
            _equalizer.ApplyRequested += OnApplyEq;
            ManualLink.Visibility = ToVisibility(Zg4Support.HasManual);
            HubLink.Visibility = ToVisibility(Zg4Support.HasHub);
            SupportLinks.Visibility = ToVisibility(Zg4Support.HasManual || Zg4Support.HasHub);
            foreach (var value in TimerMinutes) TimerChoice.Items.Add(value == ushort.MaxValue ? "关闭" : $"{value} 分钟");
            Tabs.SelectedItem = Tabs.Items[0];
            Tabs.SelectionChanged += (_, _) =>
            {
                ShowPage();
                Scroller.ChangeView(null, 0, null, true);
            };
            PlayVolume.ValueChanged += (_, _) => UpdateVolumes();
            MicVolume.ValueChanged += (_, _) => UpdateVolumes();
            PromptVolume.ValueChanged += (_, _) => UpdateVolumes();
            LightColor.ColorChanged += (_, _) => ShowColor();
            DockSlot.SelectionChanged += (_, _) => UpdateSlotSource();
            TimerChoice.SelectionChanged += (_, _) => ApplyTimer.IsEnabled = TimerChoice.SelectedIndex >= 0;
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
            bool changed = _device?.IsConnected != device?.IsConnected;
            _device = device;
            if (device == null)
            {
                _operation?.Cancel();
                _settings = null;
                Connection.Text = "接收器已断开";
                StatusText.Text = "等待接收器重新连接。";
                ShowPage();
                return;
            }
            Title = $"{device.ModelName} · 设备设置";
            DeviceName.Text = device.ModelName;
            ShowConnection(device.IsConnected);
            if (changed) _ = RefreshAsync();
        }

        private void ShowConnection(bool online)
        {
            if (_device == null) return;
            string battery = _device.HasBattery ? $"  ·  电量 {_device.Battery}%" : "";
            string charging = _device.IsCharging ? "  ·  充电中" : "";
            Connection.Text = online ? $"{_device.ConnType}  ·  已连接{battery}{charging}" : "接收器已连接  ·  耳机离线";
        }

        private void ShowPage()
        {
            int page = Tabs.Items.IndexOf(Tabs.SelectedItem);
            AudioPage.Visibility = ToVisibility(page == 0);
            EqPage.Visibility = ToVisibility(page == 1);
            DockPage.Visibility = ToVisibility(page == 2);
            DevicePage.Visibility = ToVisibility(page == 3);
            if (page == 2) UpdateSlotSource();
            bool available = _settings != null && (_settings.Headset != null || page >= 2);
            Editor.Visibility = ToVisibility(available);
            Unavailable.Visibility = ToVisibility(!available);
            Unavailable.Text = _device == null ? "请连接 ZG4 接收器。" :
                _busy ? "正在读取 ZG4 设置…" : _settings == null ? "请刷新以重新读取设备。" : "请开启耳机并连接接收器。";
        }

        private static Visibility ToVisibility(bool value) => value ? Visibility.Visible : Visibility.Collapsed;

        private void ShowActivity()
        {
            Editor.IsEnabled = !_busy;
            RefreshButton.IsEnabled = !_busy;
            Progress.Visibility = ToVisibility(_busy);
            Progress.IsIndeterminate = _busy;
            ShowPage();
        }

        private async Task RunAsync<T>(string message, Func<Zg4Device, T> work, Func<T, string> complete)
        {
            if (_closed || _busy) return;
            using var operation = new CancellationTokenSource();
            _operation = operation;
            StatusText.Text = message;
            ShowActivity();
            try
            {
                var device = new Zg4Device(_id, operation.Token);
                T result = await Task.Run(() => work(device), operation.Token);
                if (!operation.IsCancellationRequested) StatusText.Text = complete(result);
            }
            catch (OperationCanceledException) when (operation.IsCancellationRequested) { }
            catch (Exception ex)
            {
                if (operation.IsCancellationRequested) return;
                AppLog.Warn("ZG4", ex.Message);
                StatusText.Text = ex is InvalidOperationException ? ex.Message : "操作失败，请检查连接并刷新。";
            }
            finally
            {
                if (_operation == operation)
                {
                    _operation = null;
                    if (!_closed) ShowActivity();
                }
            }
        }

        private Task RefreshAsync(string prefix = "")
        {
            // 连接状态变化时作废旧操作的结果，常规电量更新则保留未提交的编辑。
            _operation?.Cancel();
            _operation = null;
            _settings = null;
            return RunAsync(prefix + "正在读取设备设置…", device => device.ReadSettings(),
                settings => prefix + LoadSettings(settings));
        }

        private async void OnRefresh(object sender, RoutedEventArgs args)
        {
            NativeCore.RapooCore_Refresh();
            await RefreshAsync();
        }

        private string LoadSettings(Zg4Device.Settings settings)
        {
            _settings = settings;
            ShowConnection(settings.Headset != null);
            if (settings.Sound != null) ShowAudio(settings.Sound);
            _equalizer.LoadDevice(settings.Eq, settings.DockIds);
            ShowSlots(settings.DockIds);
            ShowLighting(settings.Light);
            ShowTimer(settings.Shutdown);
            ShowInfo(settings.Headset, HeadsetVersion, HeadsetMac, HeadsetIds);
            ShowInfo(settings.Receiver, ReceiverVersion, ReceiverMac, ReceiverIds);
            ReceiverLabel.Text = string.IsNullOrWhiteSpace(settings.ReceiverName) ? "接收器" : $"接收器 · {settings.ReceiverName}";
            foreach (var control in ResetOptions.Children) ((Button)control).IsEnabled = settings.Headset != null;
            if (settings.Headset == null) return "耳机离线，可查看接收器和底座状态。";
            if (settings.Sound?.Complete != true || settings.Eq == null || settings.DockIds == null ||
                settings.Shutdown == null || settings.DockConnected == null ||
                (settings.DockConnected == true && settings.Light == null) ||
                settings.Headset.Firmware == null || settings.Headset.Mac == null ||
                settings.Receiver.Firmware == null || settings.Receiver.Mac == null)
                return "部分设置读取失败，相关控件已停用。请检查连接后刷新。";
            return "已读取设备设置。";
        }

        private static void ShowInfo(Zg4Device.Info? info, TextBlock version, TextBlock mac, TextBlock ids)
        {
            version.Text = info?.Firmware ?? "—";
            mac.Text = info?.Mac ?? "—";
            ids.Text = info != null ? $"0x{info.Model.Pdid:X4} / 0x{info.Model.Mid:X4}" : "—";
        }

        private static void SetVolume(Slider slider, int? value)
        {
            slider.IsEnabled = value.HasValue;
            slider.Value = value ?? slider.Minimum;
        }

        private static void SetToggle(ToggleSwitch toggle, bool? value)
        {
            toggle.IsEnabled = value.HasValue;
            toggle.IsOn = value == true;
        }

        private void ShowAudio(Zg4Device.Audio audio)
        {
            SetVolume(PlayVolume, audio.Windows.PlaybackVolume);
            SetVolume(MicVolume, audio.Windows.MicrophoneVolume);
            SetVolume(PromptVolume, audio.PromptVolume);
            SetToggle(PlayMuted, audio.Windows.PlaybackMuted);
            SetToggle(MonitorMic, audio.Windows.MicrophoneMonitor);
            SetToggle(MicrophoneMuted, audio.MicrophoneMuted);
            SetToggle(PromptMuted, audio.PromptMuted);
            MicEffect.SelectedIndex = audio.MicEffect ?? -1;
            MicEffect.IsEnabled = audio.MicEffect.HasValue;
            Surround.SelectedIndex = audio.Surround ?? -1;
            Surround.IsEnabled = audio.Surround.HasValue;
            UpdateVolumes();
        }

        private void UpdateVolumes()
        {
            var audio = _settings?.Sound;
            PlayValue.Text = audio?.Windows.PlaybackVolume == null ? "—" : $"{PlayVolume.Value:0}%";
            MicValue.Text = audio?.Windows.MicrophoneVolume == null ? "—" : $"{MicVolume.Value:0}%";
            PromptValue.Text = audio?.PromptVolume == null ? "—" : $"{PromptVolume.Value:0}/16";
        }

        private async void OnApplyAudio(object sender, RoutedEventArgs args)
        {
            if (_settings?.Sound is not { } original) return;
            var requested = new Zg4Device.Audio(new((int)PlayVolume.Value, PlayMuted.IsOn,
                (int)MicVolume.Value, MonitorMic.IsOn), MicrophoneMuted.IsOn, MicEffect.SelectedIndex,
                Surround.SelectedIndex, PromptMuted.IsOn, (int)PromptVolume.Value);
            if (requested == original)
            {
                StatusText.Text = "音频设置没有变化。";
                return;
            }
            await RunAsync("正在应用音频设置…", device => device.ApplyAudio(original, requested), result =>
            {
                _settings = _settings with { Sound = result.Actual };
                ShowAudio(result.Actual);
                if (result.Failed.Length > 0) return $"未能确认{string.Join("、", result.Failed)}，请刷新后重试。";
                return result.Actual.Complete ? "已应用音频设置。" : "已应用更改，部分设置需要重新读取。";
            });
        }

        private void OnRecordingSettings(object sender, RoutedEventArgs args)
        {
            if (!Zg4Audio.OpenRecordingSettings()) StatusText.Text = "无法打开 Windows 录音设置。";
        }

        private void OnOpenHub(object sender, RoutedEventArgs args)
        {
            StatusText.Text = Zg4Support.OpenHub() ? "固件升级由 Z HUB 管理，完成后请刷新设备。" : "无法启动 Z HUB。";
        }

        private void OnOpenManual(object sender, RoutedEventArgs args)
        {
            if (!Zg4Support.OpenManual()) StatusText.Text = "无法打开 ZG4 手册，请检查 PDF 阅读器。";
        }

        private async void OnApplyEq(object? sender, EventArgs args)
        {
            if (_settings?.Eq == null || !_equalizer.HasData) return;
            var parameters = _equalizer.GetParameters();
            await RunAsync("正在应用均衡器并核对参数…", device => device.ApplyEq(parameters), confirmed =>
            {
                if (!confirmed) return "均衡器读回与提交的参数不一致，已保留当前编辑。";
                _settings = _settings with { Eq = parameters };
                _equalizer.LoadDevice(parameters, _settings.DockIds);
                return "已将十段均衡器应用到耳机。";
            });
        }

        private void ShowSlots(byte[]? ids)
        {
            int selected = DockSlot.SelectedIndex;
            DockSlot.Items.Clear();
            DockSlot.IsEnabled = ids != null && _settings?.DockConnected == true && _equalizer.HasData;
            DockSlot.Visibility = ToVisibility(ids != null);
            if (ids != null)
            {
                for (int i = 0; i < ids.Length; i++)
                    DockSlot.Items.Add($"位置 {i + 1}    {_equalizer.DescribePreset(ids[i])}");
                DockSlot.SelectedIndex = selected;
            }
            _equalizer.UpdateDockIds(ids);
            UpdateSlotSource();
        }

        private void UpdateSlotSource()
        {
            bool available = _settings is { DockConnected: true, DockIds: not null } && _equalizer.HasData;
            ApplySlot.IsEnabled = available && DockSlot.SelectedIndex >= 0;
            if (available)
                SlotSource.Text = $"用均衡器页的当前曲线「{_equalizer.DescribePreset(_equalizer.GetParameters()[0])}」覆盖所选位置。";
            else
                SlotSource.Text = _settings?.DockConnected == true ? "连接耳机并刷新后，可分配预设。" : "连接底座并刷新后，可分配预设。";
        }

        private async void OnApplySlot(object sender, RoutedEventArgs args)
        {
            if (_settings is not { DockConnected: true, DockIds: { } ids } || !_equalizer.HasData || DockSlot.SelectedIndex < 0) return;
            int index = DockSlot.SelectedIndex;
            var parameters = _equalizer.GetParameters();
            await RunAsync("正在写入底座预设…", device => device.AssignSlot(index, parameters, ids), result =>
            {
                _settings = _settings with { DockIds = result.Ids };
                ShowSlots(result.Ids);
                return result.Confirmed ? $"位置 {index + 1} 的预设编号已确认为 {parameters[0]}。" : "未能确认底座预设，请刷新后检查。";
            });
        }

        private void ShowLighting(Zg4Device.Lighting? light)
        {
            LightControls.Visibility = ToVisibility(light != null);
            ApplyLight.IsEnabled = light != null;
            DockState.Text = _settings?.DockConnected switch
            {
                false => "底座未连接",
                true when light != null => "已连接",
                _ => "读取失败，请刷新"
            };
            if (light == null) return;
            LightMode.SelectedIndex = light.Mode;
            Brightness.Value = light.Brightness;
            Speed.Value = 11 - light.Speed;
            LightColor.Color = Color.FromArgb(255, light.Red, light.Green, light.Blue);
            ShowColor();
        }

        private void ShowColor()
        {
            var color = LightColor.Color;
            ColorSwatch.Background = new SolidColorBrush(color);
            ColorHex.Text = $"#{color.R:X2}{color.G:X2}{color.B:X2}";
        }

        private void OnDefaultLight(object sender, RoutedEventArgs args)
        {
            ShowLighting(new(3, 1, 255, 255, 0, 0));
            StatusText.Text = "已载入默认灯效，点击“应用灯光”写入底座。";
        }

        private void OnLightModeChanged(object sender, SelectionChangedEventArgs args)
        {
            int mode = LightMode.SelectedIndex;
            ChooseColor.IsEnabled = mode is 1 or 2;
            Brightness.IsEnabled = mode > 0;
            Speed.IsEnabled = mode >= 2;
        }

        private async void OnApplyLight(object sender, RoutedEventArgs args)
        {
            if (_settings?.Light == null) return;
            var color = LightColor.Color;
            var light = new Zg4Device.Lighting(LightMode.SelectedIndex, 11 - (int)Speed.Value,
                (int)Brightness.Value, color.R, color.G, color.B);
            await RunAsync("正在应用底座灯光…", device => device.ApplyLighting(light), actual =>
            {
                _settings = _settings with { Light = actual };
                ShowLighting(actual);
                return actual == light ? "已应用底座灯光。" : "未能确认底座灯光，请检查底座连接后刷新。";
            });
        }

        private void ShowTimer(Zg4Device.Timer? timer)
        {
            TimerChoice.IsEnabled = timer != null;
            TimerChoice.SelectedIndex = timer == null ? -1 : Array.IndexOf(TimerMinutes, timer.Minutes);
            ApplyTimer.IsEnabled = TimerChoice.SelectedIndex >= 0;
            TimerChoice.PlaceholderText = timer == null ? "暂不可用" : $"{timer.Minutes} 分钟";
            Remaining.Visibility = ToVisibility(timer != null && timer.Minutes != ushort.MaxValue);
            Remaining.Text = $"读取时剩余 {timer?.Remaining} 分钟";
        }

        private async void OnApplyTimer(object sender, RoutedEventArgs args)
        {
            if (_settings?.Shutdown == null || TimerChoice.SelectedIndex < 0) return;
            int minutes = TimerMinutes[TimerChoice.SelectedIndex];
            await RunAsync("正在设置定时关机…", device => device.ApplyTimer(minutes), actual =>
            {
                _settings = _settings with { Shutdown = actual };
                ShowTimer(actual);
                if (actual?.Minutes != minutes) return "未能确认关机时间，请刷新后检查。";
                return minutes == ushort.MaxValue ? "已关闭定时关机。" : $"已设置 {minutes} 分钟后关机。";
            });
        }

        private async void OnRestoreDefaults(object sender, RoutedEventArgs args) =>
            await ConfirmResetAsync(Zg4Device.ResetAction.RestoreDefaults, "恢复默认设置", "耳机当前的音频和均衡器设置将恢复为默认值。确认继续吗？");

        private async void OnFactoryReset(object sender, RoutedEventArgs args) =>
            await ConfirmResetAsync(Zg4Device.ResetAction.FactoryReset, "恢复出厂设置", "将重置耳机的全部设备设置，可能需要重新配对。确认继续吗？");

        private async void OnUnbind(object sender, RoutedEventArgs args) =>
            await ConfirmResetAsync(Zg4Device.ResetAction.Unbind, "解除配对", "耳机将与此接收器断开，需要重新配对才能使用。确认继续吗？");

        private async Task ConfirmResetAsync(Zg4Device.ResetAction action, string title, string message)
        {
            var current = _settings;
            if (current?.Headset == null || _busy) return;
            var dialog = new ContentDialog
            {
                XamlRoot = Root.XamlRoot,
                Title = title,
                Content = message,
                PrimaryButtonText = title,
                CloseButtonText = "取消",
                DefaultButton = ContentDialogButton.Close
            };
            if (await dialog.ShowAsync() != ContentDialogResult.Primary || _closed || !ReferenceEquals(current, _settings)) return;
            string? result = null;
            await RunAsync($"正在{title}…", device => device.Reset(action), acknowledged =>
                result = acknowledged ? $"已收到{title}指令的确认。" : "未收到指令确认，请检查设备状态。");
            if (result == null || _closed) return;
            NativeCore.RapooCore_Refresh();
            await RefreshAsync(result);
        }
    }
}
