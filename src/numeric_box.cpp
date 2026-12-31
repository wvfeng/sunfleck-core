#include "numeric_box.h"
#include "culture.h"
#include "ui_tree.h"
#include "utf8_text.h"
#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace numeric_box {
namespace {
int order(ui_decimal a, ui_decimal b)
{
    int result = 0;
    if (ui_decimal_compare(&a, &b, &result) != UI_OK) throw std::range_error("Invalid decimal");
    return result;
}

bool valid(const ui_numeric_options& o)
{
    return o.struct_size == sizeof(o) && o.version == 1 && o.nullable <= 1 &&
        o.has_minimum <= 1 && o.has_maximum <= 1 && (o.decimal_separator == '.' || o.decimal_separator == ',' ||
        o.decimal_separator == 0 || o.decimal_separator == UI_NUMERIC_AUTO_COMMA) &&
        o.display_digits >= -1 && o.display_digits <= 34 && order(o.step, {}) > 0 &&
        (!o.has_minimum || order(o.minimum, o.minimum) == 0) &&
        (!o.has_maximum || order(o.maximum, o.maximum) == 0) &&
        (!o.has_minimum || !o.has_maximum || order(o.minimum, o.maximum) <= 0);
}

bool within(const ui_numeric_options& o, ui_decimal n)
{
    return (!o.has_minimum || order(n, o.minimum) >= 0) && (!o.has_maximum || order(n, o.maximum) <= 0);
}

std::wstring display(ui_decimal number, int digits, char separator)
{
    if (digits >= 0 && ui_decimal_round(&number, digits, UI_DECIMAL_HALF_EVEN, &number) != UI_OK)
        throw std::range_error("Invalid decimal rounding");
    char buf[UI_DECIMAL_TEXT_CAPACITY];
    if (ui_decimal_format(&number, buf, sizeof(buf), nullptr) != UI_OK)
        throw std::range_error("Invalid numeric value");
    std::string text(buf);
    if (digits >= 0) {
        // Expand scientific notation only for a fixed-point display.
        if (auto e = text.find('e'); e != text.npos) {
            const int power = std::stoi(text.substr(e + 1));
            const bool negative = text.front() == '-';
            auto mantissa = text.substr(negative, e - negative);
            std::erase(mantissa, '.');
            const int point = power + 1;
            if (point <= 0) mantissa = "0." + std::string(-point, '0') + mantissa;
            else if (point < int(mantissa.size())) mantissa.insert(point, ".");
            else mantissa.resize(point, '0');
            text = (negative ? "-" : "") + mantissa;
        }
        if (digits) {
            if (text.find('.') == text.npos) text += '.';
            text.resize(text.find('.') + 1 + digits, '0');
        }
    }
    std::replace(text.begin(), text.end(), '.', separator);
    return std::wstring(text.begin(), text.end());
}

ui_result parse(std::wstring_view text, char separator, ui_decimal& number)
{
    std::string buffer;
    buffer.reserve(text.size());
    for (wchar_t c : text) {
        if (!c || c > 127 || (separator == ',' && c == '.')) return UI_ERROR_INVALID_ARGUMENT;
        buffer += c == separator ? '.' : char(c);
    }
    return ui_decimal_parse(buffer.c_str(), &number);
}

bool bound(const ui_node& editor)
{
    return std::any_of(editor.bindings.begin(), editor.bindings.end(),
        [](const auto& b) { return b.property == UI_PROPERTY_TEXT; });
}

template<class Action> ui_result access(ui_node* editor, Action op, bool writing = true)
{
    if (!editor || editor->kind != UI_TEXT_BOX) return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(editor->owner); status != UI_OK) return status;
    if (!editor->numeric || (writing && composing(*editor))) return UI_ERROR_INVALID_STATE;
    try { return op(*editor->numeric); }
    catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
    catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}
}

bool attribute(std::string_view name)
{
    return name == "Step" || name == "Minimum" || name == "Maximum" ||
           name == "Nullable" || name == "DisplayDigits" || name == "DecimalSeparator" || name == "Culture";
}

bool configure(const Attributes& a, ui_numeric_options& o)
{
    o = {};
    o.struct_size = sizeof(o);
    o.version = 1;
    o.display_digits = -1;
    ui_decimal_from_int(1, &o.step);
    for (const auto& [key, value] : a) {
        if (!key.starts_with(".Numeric.")) continue;
        const auto name = std::string_view(key).substr(9);
        if (name == "Minimum" || name == "Maximum" || name == "Step") {
            auto& dest = name == "Step" ? o.step : name == "Minimum" ? o.minimum : o.maximum;
            if (ui_decimal_parse(value.c_str(), &dest) != UI_OK) return false;
            if (name == "Minimum") o.has_minimum = 1;
            if (name == "Maximum") o.has_maximum = 1;
        } else if (name == "Nullable") {
            if (value != "true" && value != "false") return false;
            o.nullable = value == "true";
        } else if (name == "DecimalSeparator" && value.size() == 1) o.decimal_separator = value.front();
        else if (name == "Culture") {
            if (!culture::find(value)) return false;
        } else if (name == "DisplayDigits") {
            auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), o.display_digits);
            if (ec != std::errc{} || end != value.data() + value.size()) return false;
        } else return false;
    }
    return valid(o);
}

void format(ui_node& editor, bool editing)
{
    auto& s = *editor.numeric;
    if (s.dirty) return;
    auto text = s.present ? display(s.committed, editing ? -1 : s.options.display_digits, s.options.decimal_separator) : L"";
    if (text != editor.text) replace(editor, text);
}

ui_result assign(ui_node& editor, std::wstring_view invariant)
{
    auto& s = *editor.numeric;
    ui_decimal n{};
    if (!invariant.empty()) {
        if (parse(invariant, '.', n) != UI_OK || !within(s.options, n)) return UI_ERROR_INVALID_ARGUMENT;
    } else if (!s.options.nullable) {
        if (s.options.has_minimum && order(n, s.options.minimum) < 0) n = s.options.minimum;
        if (s.options.has_maximum && order(n, s.options.maximum) > 0) n = s.options.maximum;
    }
    const bool focused = binding_node_focused(&editor);
    const bool present = !invariant.empty() || !s.options.nullable;
    // Keep "1," and "1,20" intact while typing. Still apply a different
    // value if a setter transformed it, and format normally on focus loss.
    ui_decimal typed{};
    bool has_typed{};
    const bool preserve = focused && s.dirty &&
        std::any_of(editor.bindings.begin(), editor.bindings.end(), [](const auto& b) {
            return b.property == UI_PROPERTY_TEXT && b.normalize_on_blur;
        }) && draft(editor, typed, has_typed) == UI_OK && present == has_typed &&
        (!present || order(typed, n) == 0);
    s.committed = n;
    s.present = present;
    s.dirty = false;
    if (!preserve) format(editor, focused);
    return UI_OK;
}

ui_result draft(const ui_node& editor, ui_decimal& amount, bool& present)
{
    const auto& s = *editor.numeric;
    if (!s.dirty) { amount = s.committed; present = s.present; return UI_OK; }
    present = !editor.text.empty();
    if (!present) return s.options.nullable ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
    if (auto status = parse(editor.text, s.options.decimal_separator, amount); status != UI_OK)
        return status == UI_ERROR_OUT_OF_MEMORY ? status : UI_ERROR_INVALID_ARGUMENT;
    return within(s.options, amount) ? UI_OK : UI_ERROR_INVALID_ARGUMENT;
}
}

ui_result ui_numeric_box_configure(ui_node* editor, const ui_numeric_options* options)
{
    if (!editor || editor->kind != UI_TEXT_BOX || !options || editor->accepts_return || editor->editable_choice)
        return UI_ERROR_INVALID_ARGUMENT;
    if (auto status = binding_app_check(editor->owner); status != UI_OK) return status;
    if (numeric_box::composing(*editor) || (editor->numeric && editor->numeric->dirty)) return UI_ERROR_INVALID_STATE;
    try {
        if (!numeric_box::valid(*options)) return UI_ERROR_INVALID_ARGUMENT;
        auto next = std::make_unique<ui_node::NumericState>();
        next->options = *options;
        if (!options->decimal_separator || options->decimal_separator == UI_NUMERIC_AUTO_COMMA) {
            next->fallback_separator = options->decimal_separator ? ',' : '.';
            const auto& region = culture::effective(*editor);
            next->options.decimal_separator = *region.name ? region.decimal : next->fallback_separator;
        }
        auto old = std::exchange(editor->numeric, std::move(next));
        ui_result status;
        if (numeric_box::bound(*editor)) status = ui_node_update_target(editor, UI_PROPERTY_TEXT);
        else if (old && old->present) status = numeric_box::assign(*editor, numeric_box::display(old->committed, -1, '.'));
        else status = numeric_box::assign(*editor, editor->text);
        if (status != UI_OK) editor->numeric = std::move(old);
        return status;
    } catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
      catch (const std::range_error&) { return UI_ERROR_INVALID_ARGUMENT; }
}

ui_result ui_numeric_box_value(ui_node* editor, ui_decimal* value, uint32_t* present)
{
    if (!value || !present) return UI_ERROR_INVALID_ARGUMENT;
    return numeric_box::access(editor, [&](const auto& s) {
        *value = s.committed;
        *present = s.present;
        return UI_OK;
    }, false);
}

ui_result ui_numeric_box_edit(ui_node* editor, const char* draft)
{
    if (!draft) return UI_ERROR_INVALID_ARGUMENT;
    return numeric_box::access(editor, [&](auto& s) {
        if (std::string_view(draft).find_first_of("\r\n") != std::string_view::npos) return UI_ERROR_INVALID_ARGUMENT;
        numeric_box::replace(*editor, utf8_text::decode(draft));
        s.dirty = true;
        binding_user_changed(*editor, UI_PROPERTY_TEXT);
        return UI_OK;
    });
}

ui_result ui_numeric_box_step(ui_node* editor, int32_t direction)
{
    if (direction != -1 && direction != 1) return UI_ERROR_INVALID_ARGUMENT;
    return numeric_box::access(editor, [&](auto& s) {
        ui_decimal before{}, after{};
        bool present{};
        if (auto status = numeric_box::draft(*editor, before, present); status != UI_OK) return status;
        auto fn = direction > 0 ? ui_decimal_add_exact : ui_decimal_sub_exact;
        if (auto status = fn(&before, &s.options.step, &after); status != UI_OK) return status;
        if (!numeric_box::within(s.options, after)) return UI_ERROR_INVALID_ARGUMENT;
        const auto text = numeric_box::display(after, -1, s.options.decimal_separator);
        return ui_numeric_box_edit(editor, utf8_text::encode(text).c_str());
    });
}

ui_result ui_numeric_box_finish(ui_node* editor, uint32_t commit)
{
    if (commit > 1) return UI_ERROR_INVALID_ARGUMENT;
    return numeric_box::access(editor, [&](auto& s) {
        if (numeric_box::bound(*editor)) {
            if (commit && s.dirty) {
                if (auto status = ui_node_update_source(editor, UI_PROPERTY_TEXT); status != UI_OK) return status;
            }
            return ui_node_update_target(editor, UI_PROPERTY_TEXT);
        }
        if (commit) {
            ui_decimal value{};
            bool present{};
            if (auto status = numeric_box::draft(*editor, value, present); status != UI_OK) return status;
            s.committed = value;
            s.present = present;
        }
        s.dirty = false;
        numeric_box::format(*editor, binding_node_focused(editor));
        return UI_OK;
    });
}
