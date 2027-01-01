using System;
using System.Collections.Generic;
using System.Linq;
using BatteryMonitor.Models;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;

namespace BatteryMonitor.Views;

internal sealed class F2BindingsEditor : StackPanel
{
    private sealed record Choice(string Name, byte Type, int Parameter = 0);

    private static readonly Choice[] Defaults =
    [
        new("左键", 1, 0x100), new("右键", 1, 0x200), new("中键", 1, 0x400),
        new("后退", 1, 0x800), new("前进", 1, 0x1000), new("DPI 循环", 2, 0x100)
    ];
    private static readonly Choice[] Functions =
    [
        .. Defaults, new("DPI 增加", 2, 0x200), new("DPI 减少", 2, 0x300),
        new("向上滚动", 11, 0x100), new("向下滚动", 11, 0x200),
        new("向左滚动", 3, 0x100), new("向右滚动", 3, 0x200),
        new("键盘与组合键", 5), new("多媒体", 5, 1), new("连点", 4),
        new("宏", 6), new("配置循环", 9), new("禁用", 0)
    ];
    private static readonly Choice[] DpiLocks = [.. new[] { 400, 800, 1600, 3200, 6400, 50000 }
        .Select(dpi => new Choice($"锁定 {dpi} DPI", 10, dpi))];

    private static readonly Dictionary<F2Key, string> Media = new()
    {
        [new(2, 0xCD)] = "播放 / 暂停", [new(2, 0xB7)] = "停止播放", [new(2, 0xB6)] = "上一曲",
        [new(2, 0xB5)] = "下一曲", [new(2, 0xE2)] = "静音", [new(2, 0xE9)] = "增大音量",
        [new(2, 0xEA)] = "减小音量", [new(2, 0x6F)] = "提高亮度", [new(2, 0x70)] = "降低亮度",
        [new(2, 0x183)] = "媒体播放器", [new(2, 0x18A)] = "邮件", [new(2, 0x192)] = "计算器",
        [new(2, 0x194)] = "此电脑", [new(2, 0x223)] = "浏览器主页", [new(2, 0x221)] = "搜索",
        [new(2, 0x227)] = "刷新", [new(2, 0x22A)] = "收藏夹", [new(2, 0x226)] = "停止加载",
        [new(2, 0x225)] = "网页前进", [new(2, 0x224)] = "网页后退"
    };

    private static readonly string[] Modifiers = ["Ctrl", "Shift", "Alt", "Win"];
    private static readonly Dictionary<F2Key, string> Keyboard = BuildKeyboard();
    internal static readonly Dictionary<F2Key, string> MacroKeys = new(Keyboard)
    {
        [new(4, 1)] = "鼠标左键", [new(4, 2)] = "鼠标右键", [new(4, 4)] = "鼠标中键",
        [new(4, 8)] = "鼠标后退", [new(4, 16)] = "鼠标前进"
    };

    private static Dictionary<F2Key, string> BuildKeyboard()
    {
        var keys = new Dictionary<F2Key, string>();
        void Add(int usage, IEnumerable<string> names)
        {
            foreach (var name in names) keys.Add(new(1, (ushort)usage++), name);
        }
        Add(4, "ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890".Select(c => c.ToString()));
        Add(58, Enumerable.Range(1, 12).Select(i => "F" + i));
        Add(40, ["Enter", "Esc", "Backspace", "Tab", "空格", "-", "=", "[", "]", "\\"]);
        Add(51, [";", "'", "`", ",", ".", "/", "Caps Lock"]);
        Add(70, ["Print Screen", "Scroll Lock", "Pause", "Insert", "Home", "Page Up", "Delete", "End",
            "Page Down", "→", "←", "↓", "↑", "Num Lock"]);
        Add(84, "/ * - + Enter 1 2 3 4 5 6 7 8 9 0 .".Split(' ').Select(s => "小键盘 " + s));
        Add(101, ["菜单"]);
        for (int i = 0; i < 8; i++)
            keys.Add(new(0, (ushort)(1 << i)), (i < 4 ? "左 " : "右 ") + Modifiers[i % 4]);
        return keys;
    }

    private readonly ToggleButton[] _selectors = new ToggleButton[F2Bindings.Count];
    private readonly TextBlock[] _summaries = new TextBlock[F2Bindings.Count];
    private readonly ComboBox _function = new() { MinWidth = 0, HorizontalAlignment = HorizontalAlignment.Stretch };
    private readonly StackPanel _details = new() { Spacing = 8 };
    private readonly TextBlock _notice = new() { TextWrapping = TextWrapping.Wrap, Opacity = 0.75, VerticalAlignment = VerticalAlignment.Center };
    private readonly Button _revert = new() { Content = "撤销此键更改" };
    private readonly Button _apply;
    private F2Binding[] _buttons = [];
    private F2Bindings? _original;
    private int _selected = 3;
    private Choice[] _choices = [];
    private bool _loading;

    internal bool CanApply { get; private set; }
    internal F2Bindings Snapshot() => new([.. _buttons]);

    public F2BindingsEditor(Button apply)
    {
        _apply = apply;
        Spacing = 14;
        var title = new TextBlock { Text = "按键分配", FontSize = 16, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center };
        var reset = new Button { Content = "恢复默认按键" };
        reset.Click += (_, _) =>
        {
            _buttons = Defaults.Select(d => F2Binding.Function(d.Type, d.Parameter)).ToArray();
            SelectButton(_selected);
        };
        Children.Add(Row(title, reset));
        var buttons = new Grid { ColumnSpacing = 8, RowSpacing = 8 };
        for (int i = 0; i < _selectors.Length; i++)
        {
            int index = i;
            var label = new TextBlock { Text = i == 5 ? "底部 DPI 键" : Defaults[i].Name, FontSize = 12, Opacity = 0.75 };
            var summary = new TextBlock { TextTrimming = TextTrimming.CharacterEllipsis };
            var button = new ToggleButton
            {
                HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
                Padding = new Thickness(12, 7, 12, 7), Content = new StackPanel { Spacing = 3, Children = { label, summary } }
            };
            button.Click += (_, _) => SelectButton(index);
            buttons.Children.Add(button);
            _selectors[i] = button;
            _summaries[i] = summary;
        }
        ArrangeButtons(buttons, 3);
        buttons.SizeChanged += (_, args) =>
        {
            int columns = args.NewSize.Width >= 520 ? 3 : args.NewSize.Width >= 310 ? 2 : 1;
            if (columns != buttons.ColumnDefinitions.Count) ArrangeButtons(buttons, columns);
        };
        Children.Add(buttons);
        _revert.VerticalAlignment = VerticalAlignment.Bottom;
        _revert.Click += (_, _) =>
        {
            if (_original == null) return;
            _buttons[_selected] = _original.Buttons[_selected];
            SelectButton(_selected);
        };
        _function.SelectionChanged += (_, _) =>
        {
            if (!_loading && _function.SelectedIndex >= 0) ShowChoice(_choices[_function.SelectedIndex], false);
        };
        Children.Add(Row(_function, _revert));
        Children.Add(_details);
        Children.Add(_notice);
    }

    private static void ArrangeButtons(Grid grid, int columns)
    {
        grid.ColumnDefinitions.Clear();
        grid.RowDefinitions.Clear();
        for (int i = 0; i < columns; i++) grid.ColumnDefinitions.Add(new ColumnDefinition());
        for (int i = 0; i < grid.Children.Count; i++)
        {
            if (i % columns == 0) grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            Grid.SetRow((FrameworkElement)grid.Children[i], i / columns);
            Grid.SetColumn((FrameworkElement)grid.Children[i], i % columns);
        }
    }

    internal static Grid Row(FrameworkElement first, FrameworkElement last)
    {
        var row = new Grid { ColumnSpacing = 10 };
        row.ColumnDefinitions.Add(new ColumnDefinition());
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumn(last, 1);
        row.Children.Add(first);
        row.Children.Add(last);
        return row;
    }

    public void Load(F2Bindings bindings)
    {
        _original = bindings;
        _buttons = [.. bindings.Buttons];
        SelectButton(_selected);
    }

    private static Choice? Identify(F2Binding binding, int index)
    {
        if (!binding.IsValid) return null;
        switch (binding.Type)
        {
            case 4 when binding.Record[1] >= 3 && binding.Record[2] <= 3:
                return Functions.First(option => option.Type == 4);
            case 5 when binding.GetShortcut() is { } keys:
                if (keys.Length == 1 && Media.ContainsKey(keys[0]))
                    return Functions.First(option => option.Type == 5 && option.Parameter == 1);
                if (keys.All(Keyboard.ContainsKey) && keys.Distinct().Count() == keys.Length &&
                    (keys.Length == 1 || keys[^1].Type == 1) && keys[..^1].All(key => key.Type == 0 && key.Value <= 8))
                    return Functions.First(option => option.Type == 5 && option.Parameter == 0);
                return null;
            case 6 when binding.GetMacro(index) is { } macro && macro.Steps.All(step => MacroKeys.ContainsKey(step.Key)):
                return Functions.First(option => option.Type == 6);
            case 4 or 5 or 6: return null;
            case 10 when index == 5: return DpiLocks.FirstOrDefault(option => option.Parameter == binding.Parameter);
            default: return Functions.FirstOrDefault(option => option.Type == binding.Type && option.Parameter == binding.Parameter);
        }
    }

    private static string Describe(F2Binding binding, int index)
    {
        var choice = Identify(binding, index);
        if (choice == null) return "保留设备原设置";
        return binding.Type switch
        {
            4 => $"连点 · {binding.Record[1]} ms × {binding.Record[2]}",
            5 when choice.Parameter == 1 => Media[binding.GetShortcut()![0]],
            5 => string.Join(" + ", binding.GetShortcut()!.Select(key => Keyboard[key])),
            6 => $"宏 · {binding.GetMacro(index)!.Name}",
            _ => choice.Name
        };
    }

    private void SelectButton(int index)
    {
        if (_original == null) return;
        _loading = true;
        _selected = index;
        _choices = index == 5 ? [.. Functions, .. DpiLocks] : Functions;
        for (int i = 0; i < _buttons.Length; i++) _selectors[i].IsChecked = i == index;
        var selected = Identify(_buttons[index], index);
        _function.Header = (index == 5 ? "底部 DPI 键" : Defaults[index].Name) + "功能";
        _function.PlaceholderText = "保留设备原设置";
        _function.ItemsSource = _choices.Select(c => c.Name).ToArray();
        _function.SelectedIndex = Array.IndexOf(_choices, selected);
        _loading = false;
        ShowChoice(selected, true);
    }

    private void Changed(F2Binding binding)
    {
        _buttons[_selected] = binding;
        UpdateState();
    }

    private void UpdateState()
    {
        if (_original == null) return;
        int count = 0;
        for (int i = 0; i < _buttons.Length; i++)
        {
            string text = Describe(_buttons[i], i);
            if (!_buttons[i].Matches(_original.Buttons[i]))
            {
                count++;
                text += " · 已修改";
            }
            _summaries[i].Text = text;
            AutomationProperties.SetName(_selectors[i], Defaults[i].Name + "，" + text);
            ToolTipService.SetToolTip(_selectors[i], text);
        }
        _revert.IsEnabled = !_buttons[_selected].Matches(_original.Buttons[_selected]);
        bool onlyLeft = _buttons[_selected].IsLeft && _buttons.Count(button => button.IsLeft) == 1;
        _function.IsEnabled = !onlyLeft;
        CanApply = count != 0 && _buttons.Any(button => button.IsLeft);
        _apply.IsEnabled = CanApply;
        _notice.Text = onlyLeft ? "先将另一个按键设为左键，即可修改此键。"
            : !_buttons.Any(button => button.IsLeft) ? "请至少保留一个左键。"
            : count > 0 ? $"{count} 个按键待应用" : "";
        _notice.Visibility = _notice.Text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void ShowChoice(Choice? choice, bool load)
    {
        _details.Children.Clear();
        if (choice == null)
        {
            UpdateState();
            return;
        }
        var current = _buttons[_selected];
        switch (choice.Type)
        {
            case 4:
                ShowFire(load ? current : F2Binding.Function(4, 0x3202));
                break;
            case 5:
                ShowShortcut(choice.Parameter == 1, load ? current.GetShortcut() : null);
                break;
            case 6:
                ShowMacro(load ? current.GetMacro(_selected) : null);
                break;
            default:
                if (!load) _buttons[_selected] = F2Binding.Function(choice.Type, choice.Parameter);
                break;
        }
        UpdateState();
    }

    internal static NumberBox Number(string label, int min, int max, int value) => new()
    {
        Header = label, Minimum = min, Maximum = max, Value = value, MinWidth = 0,
        SpinButtonPlacementMode = NumberBoxSpinButtonPlacementMode.Compact
    };

    private void ShowFire(F2Binding binding)
    {
        var interval = Number("连点间隔 (ms)", 3, 255, binding.Record[1]);
        var times = Number("点击次数", 0, 3, binding.Record[2]);
        times.Width = 140;
        _details.Children.Add(Row(interval, times));
        _details.Children.Add(new TextBlock { Text = "次数为 0 时按住持续连点。", Opacity = 0.75 });
        void Update()
        {
            int ms = (int)Math.Round(double.IsNaN(interval.Value) ? 3 : interval.Value);
            int clicks = (int)Math.Round(double.IsNaN(times.Value) ? 1 : times.Value);
            interval.Value = ms;
            times.Value = clicks;
            Changed(F2Binding.Function(4, (ms << 8) | clicks));
        }
        interval.ValueChanged += (_, _) => Update();
        times.ValueChanged += (_, _) => Update();
        Changed(binding);
    }

    private void ShowShortcut(bool media, F2Key[]? existing)
    {
        var options = media ? Media : Keyboard;
        var keys = options.Keys.ToArray();
        var main = existing == null ? keys[0] : existing[^1];
        var input = new ComboBox
        {
            MinWidth = 0, HorizontalAlignment = HorizontalAlignment.Stretch,
            Header = media ? "多媒体功能" : "主键", ItemsSource = options.Values.ToArray(),
            SelectedIndex = Array.IndexOf(keys, main)
        };
        _details.Children.Add(input);
        var modifiers = new List<F2Key>(existing == null ? [] : existing[..^1]);
        var checks = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        void Update()
        {
            if (input.SelectedIndex < 0) return;
            var key = keys[input.SelectedIndex];
            checks.Visibility = key.Type == 1 ? Visibility.Visible : Visibility.Collapsed;
            Changed(F2Binding.Shortcut(key.Type == 1 ? [.. modifiers, key] : [key]));
        }
        if (!media)
        {
            for (int i = 0; i < Modifiers.Length; i++)
            {
                var key = new F2Key(0, (ushort)(1 << i));
                var check = new CheckBox { Content = Modifiers[i], MinWidth = 0, IsChecked = modifiers.Contains(key) };
                check.Click += (_, _) =>
                {
                    if (check.IsChecked == true) modifiers.Add(key);
                    else modifiers.Remove(key);
                    Update();
                };
                checks.Children.Add(check);
            }
            checks.Visibility = main.Type == 1 ? Visibility.Visible : Visibility.Collapsed;
            _details.Children.Add(checks);
        }
        input.SelectionChanged += (_, _) => Update();
        if (existing == null) Update();
    }

    private void ShowMacro(F2Macro? macro)
    {
        var edit = new Button { Content = "编辑宏" };
        if (macro != null)
        {
            var summary = new TextBlock
            {
                Text = $"{macro.Name} · {macro.Steps.Length} 个动作", VerticalAlignment = VerticalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis
            };
            _details.Children.Add(Row(summary, edit));
            edit.Click += (_, _) => EditMacro(macro);
        }
        else EditMacro(null);
    }

    private async void EditMacro(F2Macro? macro)
    {
        var original = _original;
        int index = _selected;
        var editor = new F2MacroEditor(macro) { XamlRoot = XamlRoot };
        var result = await editor.ShowAsync();
        if (original != _original || index != _selected) return;
        if (result == ContentDialogResult.Primary && editor.Result != null)
            _buttons[index] = F2Binding.Macro(index, editor.Result);
        SelectButton(index);
    }
}
