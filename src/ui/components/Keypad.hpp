#ifndef OPENDIGITIZER_UI_COMPONENTS_KEYPAD_HPP_
#define OPENDIGITIZER_UI_COMPONENTS_KEYPAD_HPP_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct TestApp;

namespace gr::od::components {

enum class TType {
    None,

    Plus,
    Minus,
    Mul,
    Div,
    Power,

    UMinus,
    Sin,
    Cos,
    Tan,
    Sinh,
    Cosh,
    Tanh,
    ASin,
    ACos,
    ATan,
    ASinh,
    ACosh,
    ATanh,

    Expr,
    POpen,
    PClose,
    Const,
    End
};

struct Token {
    TType            type = TType::None;
    std::string_view range; // binary operators include their surrounding spaces, e.g. " + "

    [[nodiscard]] constexpr bool isOperator() const noexcept { return type >= TType::Plus && type < TType::Expr; }
    [[nodiscard]] constexpr bool isValid() const noexcept { return type != TType::None && type != TType::End; }
    [[nodiscard]] constexpr bool isPOpen() const noexcept { return type == TType::POpen || (type >= TType::Sin && type <= TType::ATanh); }
};

[[nodiscard]] std::vector<Token>   tokenize(std::string_view text);
[[nodiscard]] Token                lastToken(std::string_view text);
[[nodiscard]] bool                 onlyToken(std::string_view text);
[[nodiscard]] std::optional<float> parseNumber(std::string_view number);
[[nodiscard]] std::optional<float> evaluate(std::string_view text);

enum class TrailingZeros { Significant, Ignored };
[[nodiscard]] double incrementOf(std::string_view value, TrailingZeros trailingZeros);
[[nodiscard]] int    decimalPrecision(std::string_view value, TrailingZeros trailingZeros);

struct InputKeypad {
    static constexpr const char* kPopupId             = "KeypadX";
    static constexpr const char* kContentsId          = "drawKeypad Input";
    static constexpr const char* kTextInputId         = "##hidden";
    static constexpr const char* kDecrementButtonIcon = "\u{f146}";
    static constexpr const char* kIncrementButtonIcon = "\u{f0fe}";

    enum class Button {
        NoButton,
        Period,
        EScientific,
        Sign,
        AllClear,
        Backspace,
        Enter,
        Escape,
        Alt2nd,
        AltInv,

        POpen  = '(',
        PClose = ')',

        Add     = '+',
        Sub     = '-',
        Mul     = '*',
        Div     = '/',
        Button0 = '0',
        Button1 = '1',
        Button2 = '2',
        Button3 = '3',
        Button4 = '4',
        Button5 = '5',
        Button6 = '6',
        Button7 = '7',
        Button8 = '8',
        Button9 = '9',

        Percent,
        Rcp,
        Sqr,
        Sqrt,
        Cube,
        CubeRoot,

        Sin,
        Cos,
        Tan,
        ASin,
        ACos,
        ATan,
        Sinh,
        Cosh,
        Tanh,
        ASinh,
        ACosh,
        ATanh,
        Pow = '^',
        Log,
        Ln,
        Pow10,
        PowE
    };

    [[nodiscard]] static constexpr const char* labelForButton(Button button) noexcept {
        using enum Button;
        switch (button) {
        case NoButton: return " ";
        case Period: return ".";
        case EScientific: return "EE";
        case Sign: return "±";
        case AllClear: return "AC";
        case Backspace: return "<-";
        case Enter: return "Enter";
        case Escape: return "Esc";
        case Alt2nd: return "2nd";
        case AltInv: return "Inv";
        case POpen: return "(";
        case PClose: return ")";
        case Add: return "+";
        case Sub: return "-";
        case Mul: return "*";
        case Div: return "/";
        case Button0: return "0";
        case Button1: return "1";
        case Button2: return "2";
        case Button3: return "3";
        case Button4: return "4";
        case Button5: return "5";
        case Button6: return "6";
        case Button7: return "7";
        case Button8: return "8";
        case Button9: return "9";
        case Percent: return "%";
        case Rcp: return "1/x";
        case Sqr: return "x²";
        case Sqrt: return "²√";
        case Cube: return "x³";
        case CubeRoot: return "³√";
        case Sin: return "sin";
        case Cos: return "cos";
        case Tan: return "tan";
        case ASin: return "asin";
        case ACos: return "acos";
        case ATan: return "atan";
        case Sinh: return "sinh";
        case Cosh: return "cosh";
        case Tanh: return "tanh";
        case ASinh: return "asinh";
        case ACosh: return "acosh";
        case ATanh: return "atanh";
        case Pow: return "^";
        case Log: return "Log";
        case Ln: return "Ln";
        case Pow10: return "10^";
        case PowE: return "e^";
        default: std::unreachable();
        }
    }

    [[nodiscard]] static bool edit(const std::string& key, const char* label, std::int32_t* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, std::uint32_t* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, std::int64_t* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, std::uint64_t* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, float* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, double* value, std::string_view suffix = {});
    [[nodiscard]] static bool edit(const std::string& key, const char* label, std::string* value, std::string_view suffix = {});

    static void               clearIfNewBlock(std::string_view block);
    [[nodiscard]] static bool isVisible() noexcept;

private:
    friend struct KeypadState;
    friend struct ::TestApp;

    /// @returns `text` with its last number and the sign of that number replaced by `function` of it, or null if there is no such number or no finite result
    [[nodiscard]] static std::optional<std::string> applyToLastNumber(std::string_view text, float (*function)(float));
};

} // namespace gr::od::components

#endif
