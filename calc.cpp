// calc.cpp — kalkulyatorning C++17 hisoblash dvigateli (WebAssembly va terminal uchun).
//
// Ishlash tartibi:   matn -> Lexer (tokenize) -> Parser (recursive descent) -> son -> JSON
//
// Grammatika:
//   expression := term { ('+'|'-') term }
//   term       := unary { ('*'|'/') unary | yashirin '(' }    // 2(3+4) = 14
//   unary      := ('-'|'+') unary | power
//   power      := primary [ '^' unary ]                        // o'ngdan chapga: 2^3^2 = 512
//   primary    := SON | '(' expression ')'
//
// JS bilan yagona aloqa nuqtasi:
//   extern "C" const char* evaluate(const char* expr);
//   -> {"ok":true,"result":"14"}  yoki  {"ok":false,"error":"...","pos":3}
//   pos — xato joyi JS satridagi indeks sifatida (UTF-16), ya'ni setSelectionRange uchun tayyor.
//
// Terminal uchun:
//   g++ -std=c++17 -DCALC_CLI calc.cpp -o /tmp/calc_cli && /tmp/calc_cli "2^3^2"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE  // oddiy kompilyatorda bo'sh makro
#endif

namespace {

constexpr std::size_t kMaxInputChars = 1000;  // kirish uzunligi chegarasi (belgilar)
constexpr int kMaxDepth = 64;                 // ichma-ichlik chegarasi (Wasm steki to'lmasin)

// Hisoblash xatosi: o'zbekcha xabar va xato joyi (bayt indeksi; JSON'da UTF-16 ga o'giriladi).
struct CalcError {
    std::string message;
    std::size_t pos;
};

// ---------------------------------------------------------------- UTF-8 yordamchilari

bool isContinuation(unsigned char c) { return (c & 0xC0) == 0x80; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }

// s[i] dan boshlanuvchi UTF-8 belgining bayt uzunligi (buzilgan ketma-ketlik bo'lsa 1).
std::size_t utf8Length(const std::string& s, std::size_t i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x06 ? 2 : (c >> 4) == 0x0E ? 3 : (c >> 3) == 0x1E ? 4 : 0;
    if (len == 0 || i + len > s.size()) return 1;
    for (std::size_t k = 1; k < len; ++k)
        if (!isContinuation(static_cast<unsigned char>(s[i + k]))) return 1;
    return len;
}

// Xato xabarida ko'rsatish uchun belgi: UTF-8 belgi butunligicha, ko'rinmas/buzilgan bayt esa kod bilan.
std::string describeChar(const std::string& s, std::size_t i, std::size_t len) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    char buf[16];
    if (len == 1 && c >= 0x80) {
        std::snprintf(buf, sizeof buf, "\\x%02X", c);
        return buf;
    }
    if (c < 0x20 || c == 0x7F) {
        std::snprintf(buf, sizeof buf, "U+%04X", c);
        return buf;
    }
    return s.substr(i, len);
}

// Bayt indeksini JS (UTF-16) indeksiga o'giradi: 4 baytli belgi JS'da 2 birlik egallaydi.
std::size_t utf16Index(const std::string& s, std::size_t bytePos) {
    std::size_t units = 0;
    for (std::size_t i = 0; i < bytePos && i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (!isContinuation(c)) units += (c >= 0xF0) ? 2 : 1;
    }
    return units;
}

// Bayt indeksini terminal ustuniga (belgilar soniga) o'giradi.
std::size_t charColumn(const std::string& s, std::size_t bytePos) {
    std::size_t col = 0;
    for (std::size_t i = 0; i < bytePos && i < s.size(); ++i)
        if (!isContinuation(static_cast<unsigned char>(s[i]))) ++col;
    return col;
}

// ---------------------------------------------------------------- Lexer

enum class Tok { Number, Plus, Minus, Star, Slash, Caret, LParen, RParen, End };

struct Token {
    Tok type;
    double value;     // faqat Number uchun
    std::size_t pos;  // satrdagi bayt indeksi
};

const char* symbol(Tok t) {
    switch (t) {
        case Tok::Plus: return "+";
        case Tok::Minus: return "-";
        case Tok::Star: return "*";
        case Tok::Slash: return "/";
        case Tok::Caret: return "^";
        case Tok::LParen: return "(";
        case Tok::RParen: return ")";
        default: return "";
    }
}

bool isOperator(Tok t) {
    return t == Tok::Plus || t == Tok::Minus || t == Tok::Star || t == Tok::Slash || t == Tok::Caret;
}

// Son o'qish: 3.14, .5, 5., 1e3, 1e-3. Butun "1.2.3" yoki "2e" kabi bo'lak xato hisoblanadi.
Token readNumber(const std::string& s, std::size_t& i) {
    const std::size_t start = i, n = s.size();
    std::size_t digits = 0, dots = 0;
    while (i < n && (isDigit(s[i]) || s[i] == '.')) {
        if (s[i] == '.') ++dots; else ++digits;
        ++i;
    }
    bool bad = digits == 0 || dots > 1;
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {  // ilmiy yozuv: e[+|-]raqamlar
        std::size_t j = i + 1, expDigits = 0;
        if (j < n && (s[j] == '+' || s[j] == '-')) ++j;
        while (j < n && isDigit(s[j])) { ++j; ++expDigits; }
        if (expDigits == 0) bad = true;  // "2e", "2e-"
        i = j;
        while (i < n && (isDigit(s[i]) || s[i] == '.')) { bad = true; ++i; }  // "1e3.5"
    }
    const std::string text = s.substr(start, i - start);
    if (bad) throw CalcError{"Noto'g'ri son: '" + text + "'", start};

    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) throw CalcError{"Noto'g'ri son: '" + text + "'", start};
    if (std::isinf(value)) throw CalcError{"Son juda katta: '" + text + "'", start};
    return {Tok::Number, value, start};
}

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> out;
    std::size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { ++i; continue; }
        if (isDigit(c) || c == '.') { out.push_back(readNumber(s, i)); continue; }

        Tok type;
        switch (c) {
            case '+': type = Tok::Plus; break;
            case '-': type = Tok::Minus; break;
            case '*': type = Tok::Star; break;
            case '/': type = Tok::Slash; break;
            case '^': type = Tok::Caret; break;
            case '(': type = Tok::LParen; break;
            case ')': type = Tok::RParen; break;
            default:
                throw CalcError{"Noma'lum belgi: '" + describeChar(s, i, utf8Length(s, i)) + "'", i};
        }
        out.push_back({type, 0.0, i});
        ++i;
    }
    out.push_back({Tok::End, 0.0, s.size()});
    return out;
}

// ---------------------------------------------------------------- Parser

// RAII: rekursiya chuqurligini sanaydi va chegaradan oshsa xato beradi (Wasm steki uchun).
class DepthGuard {
public:
    DepthGuard(int& depth, std::size_t pos) : depth_(depth) {
        if (depth_ >= kMaxDepth)
            throw CalcError{"Ifoda juda chuqur ichma-ich (ko'pi bilan " + std::to_string(kMaxDepth) + " daraja)", pos};
        ++depth_;
    }
    ~DepthGuard() { --depth_; }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;

private:
    int& depth_;
};

// Natijani tekshiradi: cheksizlik (overflow) va NaN ga yo'l qo'yilmaydi.
double checked(double v, std::size_t pos) {
    if (std::isnan(v)) throw CalcError{"Natija haqiqiy son emas", pos};
    if (std::isinf(v)) throw CalcError{"Natija juda katta (to'lib ketish)", pos};
    return v;
}

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tok_(std::move(tokens)) {}

    double parse() {
        if (peek().type == Tok::End) throw CalcError{"Ifoda bo'sh", 0};
        const double v = expression();
        if (peek().type != Tok::End) unexpected();  // "2 3", "2+3)"
        return v;
    }

private:
    const Token& peek() const { return tok_[p_]; }

    // To'liq operanddan keyin kutilmagan token keldi.
    [[noreturn]] void unexpected() const {
        const Token& t = peek();
        if (t.type == Tok::RParen) throw CalcError{"Ortiqcha yopuvchi qavs ')'", t.pos};
        throw CalcError{"Amal belgisi yetishmaydi", t.pos};
    }

    // expression := term { ('+'|'-') term }
    double expression() {
        double v = term();
        for (;;) {
            const Token& op = peek();
            if (op.type != Tok::Plus && op.type != Tok::Minus) return v;
            ++p_;
            const double r = term();
            v = checked(op.type == Tok::Plus ? v + r : v - r, op.pos);
        }
    }

    // term := unary { ('*'|'/') unary | yashirin '(' }
    double term() {
        double v = unary();
        for (;;) {
            const Token& op = peek();
            if (op.type == Tok::Star || op.type == Tok::Slash) {
                ++p_;
                const double r = unary();
                if (op.type == Tok::Slash) {
                    if (r == 0.0) throw CalcError{"Nolga bo'lish mumkin emas", op.pos};
                    v = checked(v / r, op.pos);
                } else {
                    v = checked(v * r, op.pos);
                }
            } else if (op.type == Tok::LParen) {  // yashirin ko'paytirish: 2(3+4)
                v = checked(v * unary(), op.pos);
            } else {
                return v;
            }
        }
    }

    // unary := ('-'|'+') unary | power
    double unary() {
        const Token& sign = peek();
        if (sign.type != Tok::Minus && sign.type != Tok::Plus) return power();
        DepthGuard guard(depth_, sign.pos);
        ++p_;
        const double v = unary();
        return sign.type == Tok::Minus ? -v : v;
    }

    // power := primary [ '^' unary ]   — daraja ko'rsatkichi unary, shuning uchun o'ngdan chapga
    double power() {
        const double base = primary();
        const Token& op = peek();
        if (op.type != Tok::Caret) return base;
        DepthGuard guard(depth_, op.pos);
        ++p_;
        const double exponent = unary();
        if (base == 0.0 && exponent < 0.0) throw CalcError{"Nolga bo'lish mumkin emas", op.pos};  // 0^-1
        if (base < 0.0 && exponent != std::floor(exponent))
            throw CalcError{"Natija haqiqiy son emas: manfiy son kasr darajaga ko'tarildi", op.pos};
        return checked(std::pow(base, exponent), op.pos);
    }

    // primary := SON | '(' expression ')'
    double primary() {
        const Token& t = peek();
        switch (t.type) {
            case Tok::Number:
                ++p_;
                return t.value;
            case Tok::LParen: {
                DepthGuard guard(depth_, t.pos);
                ++p_;
                if (peek().type == Tok::RParen) throw CalcError{"Bo'sh qavs: ichiga ifoda yozing", t.pos};
                const double v = expression();
                if (peek().type == Tok::End) throw CalcError{"Yopilmagan qavs: ')' yetishmaydi", t.pos};
                if (peek().type != Tok::RParen) unexpected();
                ++p_;
                return v;
            }
            case Tok::End:
                throw CalcError{"Ifoda tugallanmagan: son yoki '(' kutilmoqda", t.pos};
            case Tok::RParen:
                throw CalcError{"')' dan oldin son yetishmaydi", t.pos};
            default: {  // '*', '/', '^' — operand o'rnida turibdi
                const std::string sym = symbol(t.type);
                if (p_ > 0 && isOperator(tok_[p_ - 1].type))
                    throw CalcError{"Ortiqcha amal belgisi '" + sym + "'", t.pos};
                throw CalcError{"'" + sym + "' dan oldin son yetishmaydi", t.pos};
            }
        }
    }

    std::vector<Token> tok_;
    std::size_t p_ = 0;  // joriy token
    int depth_ = 0;      // joriy ichma-ichlik
};

// ---------------------------------------------------------------- Hisoblash va formatlash

double calculate(const std::string& expr) {
    std::size_t chars = 0;
    for (std::size_t i = 0; i < expr.size(); ++i) {
        if (!isContinuation(static_cast<unsigned char>(expr[i])) && ++chars > kMaxInputChars)
            throw CalcError{"Ifoda juda uzun (ko'pi bilan " + std::to_string(kMaxInputChars) + " belgi)", i};
    }
    Parser parser(tokenize(expr));
    return parser.parse();
}

// "%.15g": 0.1+0.2 -> "0.3"; "-0" esa "0" bo'ladi.
std::string formatNumber(double v) {
    if (v == 0.0) return "0";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.15g", v);
    const std::string s = buf;
    return s == "-0" ? "0" : s;
}

// JSON satri uchun escape: qo'shtirnoq, teskari chiziq va boshqaruv belgilari.
std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7F) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += ch;
                }
        }
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------- JS uchun yagona funksiya

// Natija statik satrda saqlanadi: ko'rsatkich keyingi chaqiruvgacha haqiqiy
// (cwrap 'string' uni darhol JS satriga nusxalaydi).
extern "C" EMSCRIPTEN_KEEPALIVE const char* evaluate(const char* expr) {
    static std::string json;
    const std::string input = expr ? expr : "";
    try {
        json = "{\"ok\":true,\"result\":\"" + jsonEscape(formatNumber(calculate(input))) + "\"}";
    } catch (const CalcError& e) {
        json = "{\"ok\":false,\"error\":\"" + jsonEscape(e.message) + "\",\"pos\":" +
               std::to_string(utf16Index(input, e.pos)) + "}";
    } catch (...) {
        json = "{\"ok\":false,\"error\":\"Ichki xato\",\"pos\":0}";
    }
    return json.c_str();
}

// ---------------------------------------------------------------- Terminal rejimi

#ifdef CALC_CLI
#include <iostream>

// Bitta ifodani hisoblab chiqaradi; muvaffaqiyatli bo'lsa true.
static bool runOne(const std::string& expr, bool asJson) {
    if (asJson) {  // JS ko'radigan JSON'ning o'zi
        const std::string out = evaluate(expr.c_str());
        std::printf("%s\n", out.c_str());
        return out.rfind("{\"ok\":true", 0) == 0;
    }
    try {
        std::printf("%s\n", formatNumber(calculate(expr)).c_str());
        return true;
    } catch (const CalcError& e) {
        std::printf("Xato (pos %zu): %s\n  %s\n  %s^\n", utf16Index(expr, e.pos), e.message.c_str(),
                    expr.c_str(), std::string(charColumn(expr, e.pos), ' ').c_str());
        return false;
    }
}

// Foydalanish:  calc_cli [--json] "ifoda" ...   (ifoda berilmasa stdin'dan qatorma-qator o'qiydi)
int main(int argc, char** argv) {
    bool asJson = false;
    std::vector<std::string> exprs;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--json") asJson = true; else exprs.push_back(arg);
    }
    int failures = 0;
    if (exprs.empty()) {
        for (std::string line; std::getline(std::cin, line);)
            if (!runOne(line, asJson)) ++failures;
    } else {
        for (const std::string& e : exprs)
            if (!runOne(e, asJson)) ++failures;
    }
    return failures == 0 ? 0 : 1;
}
#endif
