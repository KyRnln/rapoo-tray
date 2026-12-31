using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using BatteryMonitor.Models;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace BatteryMonitor.Views
{
    internal sealed class Zg4Equalizer : UserControl
    {
        private readonly Zg4EqLibrary _library = new(Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "BatteryMonitor", "zg4-eq.json"));
        private readonly List<Zg4EqPreset> _presets = Zg4Eq.ReadOfficialPresets();
        private byte[] _device = [];
        private byte[] _dockIds = [];
        private Zg4Eq? _eq;
        private bool _rendering;

        private readonly StackPanel _body = new() { Spacing = 14 };
        private readonly TextBlock _slot = new() { FontSize = 12, Opacity = 0.7, VerticalAlignment = VerticalAlignment.Center };
        private readonly TextBlock _status = new() { FontSize = 13, TextWrapping = TextWrapping.Wrap };
        private readonly ComboBox _preset = new() { HorizontalAlignment = HorizontalAlignment.Stretch, MinWidth = 0 };
        private readonly TextBox _name = new() { PlaceholderText = "输入预设名称", MaxLength = 40, MinWidth = 0 };
        private readonly Button _save = new() { Content = "保存预设" };
        private readonly Button _delete = new() { Content = "删除预设" };
        private readonly Slider[] _sliders = new Slider[Zg4Eq.BandCount];
        private readonly TextBlock[] _levels = new TextBlock[Zg4Eq.BandCount];
        private readonly TextBlock[] _frequencies = new TextBlock[Zg4Eq.BandCount];
        private readonly ComboBox _band = new() { Header = "频段", HorizontalAlignment = HorizontalAlignment.Stretch, MinWidth = 0 };
        private readonly ComboBox _filter = new() { Header = "滤波器", HorizontalAlignment = HorizontalAlignment.Stretch, MinWidth = 0 };
        private readonly NumberBox _frequency = Number("频率 (Hz)", 20, 20000, 10);
        private readonly NumberBox _q = Number("Q 值", 0.1, 10, 0.1);
        private readonly NumberBox _gain = Number("增益 (dB)", -18, 18, 0.5);
        private readonly NumberBox _master = Number("总增益 (dB)", -18, 18, 1);

        public event EventHandler? ApplyRequested;
        public bool HasData => _eq != null;
        public byte[] GetParameters() => _eq?.Encode() ?? [];
        internal void UpdateDockIds(byte[]? dockIds) => _dockIds = dockIds?.ToArray() ?? [];

        internal string DescribePreset(byte id)
        {
            var preset = _presets.FirstOrDefault(p => p.Id == id);
            return preset == null ? $"预设 {id}" : $"{preset.Name}（{id}）";
        }

        public Zg4Equalizer()
        {
            var title = new TextBlock { Text = "十段均衡器", FontSize = 16, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold };
            var header = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12, Children = { title, _slot } };
            var content = new StackPanel { Spacing = 12, Children = { header, _body, _status } };
            var card = new Border
            {
                Padding = new Thickness(18, 14, 18, 14), CornerRadius = new CornerRadius(8),
                BorderThickness = new Thickness(1), Child = content
            };
            void UpdateColors()
            {
                card.Background = CardBrush("CardBackgroundFillColorDefaultBrush", 20);
                card.BorderBrush = CardBrush("CardStrokeColorDefaultBrush", 30);
            }
            UpdateColors();
            ActualThemeChanged += (_, _) => UpdateColors();
            Content = card;
            HorizontalContentAlignment = HorizontalAlignment.Stretch;
            _body.Children.Add(BuildPresets());
            _body.Children.Add(BuildSliders());
            _body.Children.Add(BuildParameters());
            _body.Children.Add(BuildActions());
            LoadDevice(null, null);
        }

        public void LoadDevice(byte[]? parameters, byte[]? dockIds)
        {
            _eq = Zg4Eq.Decode(parameters);
            _body.Visibility = HasData ? Visibility.Visible : Visibility.Collapsed;
            UpdateDockIds(dockIds);
            _device = parameters?.ToArray() ?? [];
            if (!HasData)
            {
                _slot.Text = "";
                Message("暂未读取到有效的十段均衡器数据，请刷新设备状态。");
                return;
            }
            AccessLibrary(() => BindPresets(_library.Read(), null), loading: true);
        }

        private Grid BuildPresets()
        {
            AutomationProperties.SetName(_preset, "选择均衡器预设");
            AutomationProperties.SetName(_name, "预设名称");
            _preset.SelectionChanged += (_, _) =>
            {
                if (!_rendering && _preset.SelectedIndex >= 0) SelectPreset();
            };
            _name.TextChanged += (_, _) => UpdateSaveButton();
            _save.Click += (_, _) => AccessLibrary(() =>
            {
                string name = _name.Text.Trim();
                if (_eq == null || name.Length == 0) return;
                var presets = _library.Save(name, _eq, SelectedPreset, _dockIds.Append(_device[0]));
                BindPresets(presets, name);
                Message("已保存到本地。");
            });
            _delete.Click += (_, _) => AccessLibrary(() =>
            {
                if (SelectedPreset is not { IsLocal: true } selected) return;
                BindPresets(_library.Delete(selected), null);
                Message("已删除本地预设。");
            });
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { _save, _delete } };
            return AdaptiveGrid(210, _preset, _name, buttons);
        }

        private Zg4EqPreset? SelectedPreset => _preset.SelectedIndex > 0 ? _presets[_preset.SelectedIndex - 1] : null;

        private void UpdateSaveButton()
        {
            string name = _name.Text.Trim();
            _save.IsEnabled = name.Length != 0;
            _save.Content = SelectedPreset switch
            {
                { IsLocal: false } => "另存到本地",
                { } local when string.Equals(local.Name, name, StringComparison.OrdinalIgnoreCase) => "更新预设",
                _ => "保存预设"
            };
        }

        private void BindPresets(List<Zg4EqPreset> presets, string? name)
        {
            _rendering = true;
            _preset.Items.Clear();
            _presets.RemoveAll(p => p.IsLocal);
            _presets.AddRange(presets);
            _preset.Items.Add("耳机当前设置");
            foreach (var preset in _presets)
            {
                string category = preset.Id switch
                {
                    <= 2 => "官方",
                    <= 12 => "音乐",
                    <= 22 => "游戏",
                    _ => "本地"
                };
                _preset.Items.Add($"{category} · {preset.Name}");
            }
            _preset.SelectedIndex = _presets.FindIndex(p => p.IsLocal && p.Name == name) + 1;
            _rendering = false;
            SelectPreset();
        }

        private void SelectPreset()
        {
            var preset = SelectedPreset;
            _eq = Zg4Eq.Decode(preset?.Parameters ?? _device);
            _delete.IsEnabled = preset is { IsLocal: true };
            _name.Text = preset?.Name ?? "";
            UpdateSaveButton();
            Message("");
            Render();
        }

        private void AccessLibrary(Action action, bool loading = false)
        {
            try
            {
                action();
            }
            catch (Exception ex) when (ex is IOException or InvalidDataException or JsonException or UnauthorizedAccessException)
            {
                if (loading) BindPresets([], null);
                Message("无法读写本地预设，请检查 BatteryMonitor 目录下的 zg4-eq.json。");
            }
            catch (InvalidOperationException ex)
            {
                Message(ex.Message);
            }
        }

        private void Message(string text)
        {
            _status.Text = text;
            _status.Visibility = text.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        }

        private Grid BuildSliders()
        {
            var columns = new FrameworkElement[Zg4Eq.BandCount];
            for (int i = 0; i < columns.Length; i++)
            {
                int index = i;
                _band.Items.Add($"第 {i + 1} 段");
                var slider = _sliders[i] = new Slider
                {
                    Orientation = Orientation.Vertical, Height = 132, Width = 36, MinWidth = 0,
                    Minimum = -18, Maximum = 18, StepFrequency = 0.1, SmallChange = 0.1, LargeChange = 1,
                    HorizontalAlignment = HorizontalAlignment.Center
                };
                slider.GotFocus += (_, _) => _band.SelectedIndex = index;
                slider.ValueChanged += (_, e) =>
                {
                    if (_rendering || _eq == null || !_eq.Bands[index].SupportsGain) return;
                    _eq.Bands[index].Gain = Math.Round(e.NewValue, 1, MidpointRounding.AwayFromZero);
                    Message("");
                    if (_band.SelectedIndex == index) Render();
                    else _band.SelectedIndex = index;
                };
                _levels[i] = new TextBlock { HorizontalAlignment = HorizontalAlignment.Center, FontSize = 12 };
                _frequencies[i] = new TextBlock { HorizontalAlignment = HorizontalAlignment.Center, FontSize = 12 };
                columns[i] = new StackPanel { Spacing = 3, Children = { _levels[i], slider, _frequencies[i] } };
            }
            _band.SelectedIndex = 0;
            return AdaptiveGrid(49, columns);
        }

        private Grid BuildParameters()
        {
            foreach (var type in new[] { "高通", "低通", "峰值", "高频搁架", "低频搁架" }) _filter.Items.Add(type);
            _band.SelectionChanged += (_, _) => Render();
            _filter.SelectionChanged += (_, _) =>
            {
                if (_rendering || _eq == null || _filter.SelectedIndex < 0) return;
                _eq.Bands[_band.SelectedIndex].ChangeType(_filter.SelectedIndex);
                Message("");
                Render();
            };
            Edit(_frequency, 0, (band, value) => band.Frequency = (int)value);
            Edit(_q, 1, (band, value) => band.Q = value);
            Edit(_gain, 1, (band, value) => band.Gain = value);
            Edit(_master, 2, (_, value) => _eq!.MasterGain = value);
            return AdaptiveGrid(118, _band, _frequency, _filter, _q, _gain, _master);
        }

        private void Edit(NumberBox input, int decimals, Action<Zg4Eq.Band, double> assign)
        {
            input.ValueChanged += (_, e) =>
            {
                if (_rendering || _eq == null) return;
                if (double.IsFinite(e.NewValue))
                {
                    double value = Math.Clamp(e.NewValue, input.Minimum, input.Maximum);
                    assign(_eq.Bands[_band.SelectedIndex], Math.Round(value, decimals, MidpointRounding.AwayFromZero));
                    Message("");
                }
                Render();
            };
        }

        private StackPanel BuildActions()
        {
            var reset = new Button { Content = "增益归零" };
            reset.Click += (_, _) =>
            {
                if (_eq == null) return;
                _eq.MasterGain = 0;
                foreach (var band in _eq.Bands) band.Gain = 0;
                Message("");
                Render();
            };
            var apply = new Button { Content = "应用到耳机" };
            if (Application.Current.Resources.TryGetValue("AccentButtonStyle", out var style) && style is Style accent)
                apply.Style = accent;
            apply.Click += (_, _) =>
            {
                if (HasData) ApplyRequested?.Invoke(this, EventArgs.Empty);
            };
            return new StackPanel
            {
                Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right,
                Spacing = 8, Children = { reset, apply }
            };
        }

        private void Render()
        {
            if (_rendering || _eq == null || _band.SelectedIndex < 0) return;
            _rendering = true;
            var selected = _eq.Bands[_band.SelectedIndex];
            _slot.Text = DescribePreset(_eq.SlotId);
            _master.Value = _eq.MasterGain;
            _frequency.Value = selected.Frequency;
            _q.Value = selected.Q;
            _gain.Value = selected.Gain;
            _gain.IsEnabled = selected.SupportsGain;
            _filter.SelectedIndex = selected.Type;
            for (int i = 0; i < _eq.Bands.Length; i++)
            {
                var band = _eq.Bands[i];
                _sliders[i].IsEnabled = band.SupportsGain;
                _sliders[i].Value = band.Gain;
                _levels[i].Text = band.SupportsGain ? band.Gain.ToString("+0.0;-0.0;0.0") : "—";
                _frequencies[i].Text = band.Frequency.ToString();
                _frequencies[i].Opacity = i == _band.SelectedIndex ? 1 : 0.7;
                _frequencies[i].FontWeight = i == _band.SelectedIndex
                    ? Microsoft.UI.Text.FontWeights.Bold : Microsoft.UI.Text.FontWeights.Normal;
                AutomationProperties.SetName(_sliders[i], $"第 {i + 1} 段，{band.Frequency} Hz 增益 (dB)");
            }
            _rendering = false;
        }

        private static NumberBox Number(string label, double min, double max, double step) => new()
        {
            Header = label, Minimum = min, Maximum = max, SmallChange = step, MinWidth = 0,
            SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact
        };

        private static Brush CardBrush(string key, byte opacity) =>
            Application.Current.Resources.TryGetValue(key, out var value) && value is Brush brush
                ? brush : new SolidColorBrush(Windows.UI.Color.FromArgb(opacity, 128, 128, 128));

        private static Grid AdaptiveGrid(int minWidth, params FrameworkElement[] children)
        {
            var grid = new Grid { ColumnSpacing = 8, RowSpacing = 10 };
            foreach (var child in children) grid.Children.Add(child);
            void ArrangeColumns(double width)
            {
                int columns = children.Length;
                while (columns > 1 && (width < columns * minWidth || children.Length % columns != 0)) columns--;
                if (columns == grid.ColumnDefinitions.Count) return;
                grid.ColumnDefinitions.Clear();
                grid.RowDefinitions.Clear();
                for (int i = 0; i < columns; i++) grid.ColumnDefinitions.Add(new ColumnDefinition());
                for (int i = 0; i < children.Length; i++)
                {
                    if (i % columns == 0) grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
                    Grid.SetRow(children[i], i / columns);
                    Grid.SetColumn(children[i], i % columns);
                }
            }
            ArrangeColumns(double.PositiveInfinity);
            grid.SizeChanged += (_, e) => ArrangeColumns(e.NewSize.Width);
            return grid;
        }
    }
}
