using System;
using System.Collections.Generic;
using System.Linq;
using BatteryMonitor.Models;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using static BatteryMonitor.Views.F2BindingsEditor;

namespace BatteryMonitor.Views;

internal sealed class F2MacroEditor : ContentDialog
{
    private readonly TextBox _name = new() { Header = "宏名称", MaxLength = 30, MinWidth = 0 };
    private readonly ComboBox _mode = new()
    {
        Header = "执行方式", Width = 176,
        ItemsSource = new[] { "指定次数", "按住循环", "再次按下停止", "按任意键停止" }
    };
    private readonly NumberBox _repeat = Number("次数", 1, 250, 1);
    private readonly ListView _list = new() { Height = 154, SelectionMode = ListViewSelectionMode.Single };
    private readonly List<F2Step> _steps = [];
    private readonly F2Key[] _keys = MacroKeys.Keys.ToArray();
    private readonly ComboBox _key = new()
    {
        Header = "按键", MinWidth = 0, HorizontalAlignment = HorizontalAlignment.Stretch,
        ItemsSource = MacroKeys.Values.ToArray(), SelectedIndex = 0
    };
    private readonly ComboBox _action = new()
    {
        Header = "动作", Width = 100, ItemsSource = new[] { "单击", "按下", "释放" }, SelectedIndex = 0
    };
    private readonly NumberBox _delay = Number("动作后延时 (ms)", 0, 65535, 50);
    private readonly TextBlock _notice = new() { Opacity = 0.8, TextWrapping = TextWrapping.Wrap };
    private readonly Button _up = new() { Content = "上移" };
    private readonly Button _down = new() { Content = "下移" };
    private readonly Button _delete = new() { Content = "删除" };
    private readonly Button _replace = new() { Content = "替换所选" };
    public F2Macro? Result { get; private set; }

    public F2MacroEditor(F2Macro? macro)
    {
        Title = "编辑按键宏";
        PrimaryButtonText = "使用此宏";
        CloseButtonText = "取消";
        _repeat.Width = 92;
        _delay.Width = 142;
        _name.Text = macro?.Name ?? "新宏";
        _mode.SelectionChanged += (_, _) => _repeat.IsEnabled = _mode.SelectedIndex == 0;
        _mode.SelectedIndex = macro?.Repeat switch { 254 => 1, 253 => 2, 255 => 3, _ => 0 };
        _repeat.Value = macro is { Repeat: <= 250 } ? macro.Repeat : 1;
        if (macro != null) _steps.AddRange(macro.Steps);

        var insert = new Button { Content = "插入动作" };
        insert.Click += (_, _) => Insert(replace: false);
        _replace.Click += (_, _) => Insert(replace: true);
        _list.SelectionChanged += (_, _) => SelectStep();
        _delete.Click += (_, _) =>
        {
            int index = _list.SelectedIndex;
            if (index < 0) return;
            _steps.RemoveAt(index);
            Render(Math.Min(index, _steps.Count - 1));
        };
        _up.Click += (_, _) => Move(-1);
        _down.Click += (_, _) => Move(1);
        Content = new StackPanel
        {
            Spacing = 12, Width = 444,
            Children =
            {
                Row(_name, Horizontal(_mode, _repeat)), _list,
                Row(_key, Horizontal(_action, _delay)),
                Row(Horizontal(insert, _replace), Horizontal(_up, _down, _delete)), _notice
            }
        };
        PrimaryButtonClick += Confirm;
        Render(_steps.Count - 1);
    }

    private static StackPanel Horizontal(params FrameworkElement[] controls)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        foreach (var control in controls) row.Children.Add(control);
        return row;
    }

    private void Move(int delta)
    {
        int start = _list.SelectedIndex;
        int end = start + delta;
        if (start < 0 || end < 0 || end >= _steps.Count) return;
        (_steps[start], _steps[end]) = (_steps[end], _steps[start]);
        Render(end);
    }

    private void Insert(bool replace)
    {
        int selected = _list.SelectedIndex;
        if (_key.SelectedIndex < 0 || (replace && selected < 0)) return;
        int count = _action.SelectedIndex == 0 ? 2 : 1;
        if (_steps.Count + count - (replace ? 1 : 0) > 70)
        {
            _notice.Text = "最多 70 个动作，单击会插入按下和释放两个动作。";
            return;
        }
        if (double.IsNaN(_delay.Value))
        {
            _notice.Text = "请填写动作后的延时（0 至 65535 毫秒）。";
            return;
        }
        int index = selected < 0 ? _steps.Count : selected + 1;
        if (replace)
        {
            _steps.RemoveAt(selected);
            index = selected;
        }
        var key = _keys[_key.SelectedIndex];
        if (count == 2) _steps.Insert(index++, new(key, true, 30));
        _steps.Insert(index, new(key, _action.SelectedIndex == 1, (ushort)Math.Round(_delay.Value)));
        Render(index);
        if (count == 2) _action.SelectedIndex = 0;
    }

    private void Render(int selected)
    {
        _list.Items.Clear();
        for (int i = 0; i < _steps.Count; i++)
        {
            var step = _steps[i];
            string action = step.Pressed ? "按下" : "释放";
            _list.Items.Add($"{i + 1}.   {action}   {MacroKeys[step.Key]}    ·    延时 {step.Delay} ms");
        }
        _list.SelectedIndex = selected;
        if (selected >= 0) _list.ScrollIntoView(_list.SelectedItem);
        SelectStep();
        _notice.Text = $"{_steps.Count} / 70 个动作。单击会插入按下和释放，间隔 30 ms。";
    }

    private void SelectStep()
    {
        int index = _list.SelectedIndex;
        _delete.IsEnabled = _replace.IsEnabled = index >= 0;
        _up.IsEnabled = index > 0;
        _down.IsEnabled = index >= 0 && index + 1 < _steps.Count;
        if (index < 0) return;
        var step = _steps[index];
        _key.SelectedIndex = Array.IndexOf(_keys, step.Key);
        _action.SelectedIndex = step.Pressed ? 1 : 2;
        _delay.Value = step.Delay;
    }

    private void Confirm(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        byte repeat = _mode.SelectedIndex switch
        {
            1 => 254, 2 => 253, 3 => 255,
            _ => double.IsNaN(_repeat.Value) ? (byte)0 : (byte)Math.Round(_repeat.Value)
        };
        var macro = new F2Macro(_name.Text.Trim(), repeat, [.. _steps]);
        try
        {
            F2Binding.Macro(0, macro);
            Result = macro;
        }
        catch (InvalidOperationException ex)
        {
            _notice.Text = ex.Message;
            args.Cancel = true;
        }
    }
}
