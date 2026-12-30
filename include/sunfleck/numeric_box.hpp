#pragma once
#include <sunfleck/decimal.hpp>
#include <optional>

namespace sunfleck {
class NumericBox {
    Node editor_;
public:
    struct Options {
        std::optional<decimal> minimum, maximum;
        decimal step{1};
        bool nullable = false;
        int displayDigits = -1;
        char decimalSeparator = '.';
    };
    // Wrap a NumericBox declared by Fleck.
    explicit NumericBox(Node editor) : editor_(editor) { (void)value(); }
    explicit NumericBox(App& app) : NumericBox(app, Options{}) {}
    NumericBox(App& app, const Options& options) : editor_(app.createNode(UI_TEXT_BOX)) { configure(options); }
    Node editor() const { return editor_; }
    void configure(const Options& options) const {
        ui_numeric_options native{};
        native.struct_size = sizeof(native);
        native.version = 1;
        if (options.minimum) { native.has_minimum = 1; native.minimum = options.minimum->nativeValue(); }
        if (options.maximum) { native.has_maximum = 1; native.maximum = options.maximum->nativeValue(); }
        native.step = options.step.nativeValue();
        native.nullable = options.nullable;
        native.display_digits = options.displayDigits;
        native.decimal_separator = options.decimalSeparator;
        detail::check(ui_numeric_box_configure(editor_.nativeHandle(), &native));
    }
    std::optional<decimal> value() const {
        ui_decimal number{};
        uint32_t present = 0;
        detail::check(ui_numeric_box_value(editor_.nativeHandle(), &number, &present));
        return present ? std::optional{decimal(number)} : std::nullopt;
    }
    void edit(const char* text) const { detail::check(ui_numeric_box_edit(editor_.nativeHandle(), text)); }
    void step(int direction) const { detail::check(ui_numeric_box_step(editor_.nativeHandle(), direction)); }
    bool tryCommit() const {
        const auto result = ui_numeric_box_finish(editor_.nativeHandle(), 1);
        if (result == UI_ERROR_INVALID_ARGUMENT) return false;
        detail::check(result);
        return true;
    }
    void cancel() const { detail::check(ui_numeric_box_finish(editor_.nativeHandle(), 0)); }
};
}
