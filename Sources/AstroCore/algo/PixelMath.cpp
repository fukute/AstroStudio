#include "algo/PixelMath.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include "i18n/I18n.hpp"

namespace astro {

namespace {

enum Code : int {
    C_CONST, C_VAR, C_NEG, C_NOT, C_ADD, C_SUB, C_MUL, C_DIV, C_MOD, C_POW, C_LT, C_GT, C_LE, C_GE, C_EQ, C_NE,
    C_AND, C_OR, C_SELECT,
    F_ABS, F_SQRT, F_EXP, F_LN, F_LOG10, F_LOG2, F_SIN, F_COS, F_TAN, F_ASIN, F_ACOS, F_ATAN, F_ATAN2, F_POW,
    F_MIN, F_MAX, F_CLAMP, F_CLAMP01, F_FLOOR, F_CEIL, F_ROUND, F_SIGN, F_MIX, F_MTF, F_STEP, F_SMOOTHSTEP
};

struct FuncInfo {
    const char* name;
    int code;
    int minArgs, maxArgs;  // maxArgs < 0: any number
};

const FuncInfo kFuncs[] = {
    {"abs", F_ABS, 1, 1},     {"sqrt", F_SQRT, 1, 1},   {"exp", F_EXP, 1, 1},     {"ln", F_LN, 1, 1},
    {"log", F_LN, 1, 1},      {"log10", F_LOG10, 1, 1}, {"log2", F_LOG2, 1, 1},   {"sin", F_SIN, 1, 1},
    {"cos", F_COS, 1, 1},     {"tan", F_TAN, 1, 1},     {"asin", F_ASIN, 1, 1},   {"acos", F_ACOS, 1, 1},
    {"atan", F_ATAN, 1, 1},   {"atan2", F_ATAN2, 2, 2}, {"pow", F_POW, 2, 2},     {"min", F_MIN, 2, -1},
    {"max", F_MAX, 2, -1},    {"clamp", F_CLAMP, 1, 3}, {"floor", F_FLOOR, 1, 1}, {"ceil", F_CEIL, 1, 1},
    {"round", F_ROUND, 1, 1}, {"sign", F_SIGN, 1, 1},   {"mix", F_MIX, 3, 3},     {"iif", C_SELECT, 3, 3},
    {"mtf", F_MTF, 2, 2},     {"step", F_STEP, 2, 2},   {"smoothstep", F_SMOOTHSTEP, 3, 3},
};

struct VarInfo {
    const char* name;
    int index;
};

const VarInfo kVars[] = {
    {"t", PV_T},   {"$t", PV_T},     {"r", PV_R},     {"g", PV_G},       {"b", PV_B},     {"l", PV_L},
    {"s", PV_S},   {"sr", PV_SR},    {"sg", PV_SG},   {"sb", PV_SB},     {"sl", PV_SL},   {"x", PV_X},
    {"y", PV_Y},   {"w", PV_W},      {"h", PV_H},     {"c", PV_C},       {"med", PV_MED}, {"mad", PV_MAD},
    {"mean", PV_MEAN},
};

}  // namespace

struct PixelParser {
    const std::string& src;
    size_t pos = 0;
    PixelExpression& out;
    int depth = 0;

    PixelParser(const std::string& s, PixelExpression& e) : src(s), out(e) {}

    [[noreturn]] void fail(const std::string& msg) const {
        throw std::runtime_error(tr("ピクセル演算の式: ") + msg + tr("（") + std::to_string(pos + 1) + tr(" 文字目）"));
    }

    void skip() {
        while (pos < src.size() && std::isspace(static_cast<unsigned char>(src[pos]))) ++pos;
    }

    bool accept(const char* tok) {
        skip();
        const size_t n = std::char_traits<char>::length(tok);
        if (src.compare(pos, n, tok) == 0) {
            // "<" must not match the start of "<=" etc.
            if (n == 1 && (tok[0] == '<' || tok[0] == '>' || tok[0] == '!' || tok[0] == '=') && pos + 1 < src.size() &&
                src[pos + 1] == '=')
                return false;
            if (n == 1 && (tok[0] == '&' || tok[0] == '|')) return false;
            pos += n;
            return true;
        }
        return false;
    }

    void emit(int code, double v, int pops, int pushes) {
        out.ops_.push_back({code, v});
        depth += pushes - pops;
        out.depth_ = std::max(out.depth_, depth);
        if (out.depth_ > 60) fail(tr("式が複雑すぎます"));
    }

    void parse() {
        ternary();
        skip();
        if (pos != src.size()) fail(tr("余分な文字 \"") + src.substr(pos, 8) + "\"");
        if (depth != 1) fail(tr("式が正しくありません"));
    }

    void ternary() {
        logicalOr();
        if (accept("?")) {
            ternary();
            if (!accept(":")) fail(tr("「:」がありません"));
            ternary();
            emit(C_SELECT, 3, 3, 1);
        }
    }

    void logicalOr() {
        logicalAnd();
        for (;;) {
            skip();
            if (src.compare(pos, 2, "||") == 0) { pos += 2; logicalAnd(); emit(C_OR, 0, 2, 1); }
            else break;
        }
    }

    void logicalAnd() {
        comparison();
        for (;;) {
            skip();
            if (src.compare(pos, 2, "&&") == 0) { pos += 2; comparison(); emit(C_AND, 0, 2, 1); }
            else break;
        }
    }

    void comparison() {
        additive();
        for (;;) {
            skip();
            int code = -1;
            if (src.compare(pos, 2, "<=") == 0) { pos += 2; code = C_LE; }
            else if (src.compare(pos, 2, ">=") == 0) { pos += 2; code = C_GE; }
            else if (src.compare(pos, 2, "==") == 0) { pos += 2; code = C_EQ; }
            else if (src.compare(pos, 2, "!=") == 0) { pos += 2; code = C_NE; }
            else if (pos < src.size() && src[pos] == '<') { pos += 1; code = C_LT; }
            else if (pos < src.size() && src[pos] == '>') { pos += 1; code = C_GT; }
            if (code < 0) break;
            additive();
            emit(code, 0, 2, 1);
        }
    }

    void additive() {
        multiplicative();
        for (;;) {
            if (accept("+")) { multiplicative(); emit(C_ADD, 0, 2, 1); }
            else if (accept("-")) { multiplicative(); emit(C_SUB, 0, 2, 1); }
            else break;
        }
    }

    void multiplicative() {
        unary();
        for (;;) {
            if (accept("*")) { unary(); emit(C_MUL, 0, 2, 1); }
            else if (accept("/")) { unary(); emit(C_DIV, 0, 2, 1); }
            else if (accept("%")) { unary(); emit(C_MOD, 0, 2, 1); }
            else break;
        }
    }

    void unary() {
        if (accept("-")) { unary(); emit(C_NEG, 0, 1, 1); return; }
        if (accept("+")) { unary(); return; }
        if (accept("!")) { unary(); emit(C_NOT, 0, 1, 1); return; }
        power();
    }

    void power() {
        primary();
        if (accept("^")) {
            unary();  // right associative, binds tighter than unary minus on the left: -2^2 = -4
            emit(C_POW, 0, 2, 1);
        }
    }

    void primary() {
        skip();
        if (pos >= src.size()) fail(tr("式が途中で終わっています"));
        const char ch = src[pos];
        if (std::isdigit(static_cast<unsigned char>(ch)) || (ch == '.' && pos + 1 < src.size() &&
                                                             std::isdigit(static_cast<unsigned char>(src[pos + 1])))) {
            const char* begin = src.c_str() + pos;
            char* end = nullptr;
            const double v = std::strtod(begin, &end);
            pos += static_cast<size_t>(end - begin);
            emit(C_CONST, v, 0, 1);
            return;
        }
        if (ch == '(') {
            ++pos;
            ternary();
            if (!accept(")")) fail(tr("「)」がありません"));
            return;
        }
        if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '$' || ch == '_') {
            std::string name;
            while (pos < src.size() && (std::isalnum(static_cast<unsigned char>(src[pos])) || src[pos] == '_' ||
                                        (name.empty() && src[pos] == '$')))
                name += static_cast<char>(std::tolower(static_cast<unsigned char>(src[pos++])));
            skip();
            if (pos < src.size() && src[pos] == '(') {
                ++pos;
                const FuncInfo* f = nullptr;
                for (const auto& fi : kFuncs)
                    if (name == fi.name) f = &fi;
                if (!f) fail(tr("関数「") + name + tr("」はありません"));
                int argc = 0;
                skip();
                if (pos < src.size() && src[pos] == ')') {
                    ++pos;
                } else {
                    for (;;) {
                        ternary();
                        ++argc;
                        if (accept(",")) continue;
                        if (!accept(")")) fail(tr("「)」がありません"));
                        break;
                    }
                }
                if (argc < f->minArgs || (f->maxArgs >= 0 && argc > f->maxArgs))
                    fail(tr("関数「") + name + tr("」の引数の数が違います"));
                int code = f->code;
                if (code == F_CLAMP && argc == 1) code = F_CLAMP01;
                else if (code == F_CLAMP && argc == 2) fail(tr("clamp は clamp(x) か clamp(x, 下限, 上限) です"));
                emit(code, argc, argc, 1);
                return;
            }
            if (name == "pi") { emit(C_CONST, 3.14159265358979323846, 0, 1); return; }
            if (name == "e") { emit(C_CONST, 2.71828182845904523536, 0, 1); return; }
            for (const auto& v : kVars)
                if (name == v.name) {
                    out.used_[v.index] = true;
                    emit(C_VAR, v.index, 0, 1);
                    return;
                }
            fail(tr("「") + name + tr("」は使えない名前です"));
        }
        fail(std::string(tr("予期しない文字 \"")) + ch + "\"");
    }
};

PixelExpression::PixelExpression(const std::string& text) {
    PixelParser p(text, *this);
    p.parse();
}

double PixelExpression::eval(const double* vars) const {
    double st[64];
    int sp = 0;
    for (const Op& op : ops_) {
        switch (op.code) {
        case C_CONST: st[sp++] = op.value; break;
        case C_VAR: st[sp++] = vars[static_cast<int>(op.value)]; break;
        case C_NEG: st[sp - 1] = -st[sp - 1]; break;
        case C_NOT: st[sp - 1] = st[sp - 1] == 0 ? 1 : 0; break;
#define BIN(CODE, EXPR) \
    case CODE: { const double b = st[--sp]; const double a = st[sp - 1]; st[sp - 1] = (EXPR); break; }
        BIN(C_ADD, a + b)
        BIN(C_SUB, a - b)
        BIN(C_MUL, a * b)
        BIN(C_DIV, b != 0 ? a / b : 0.0)
        BIN(C_MOD, b != 0 ? std::fmod(a, b) : 0.0)
        BIN(C_POW, std::pow(a, b))
        BIN(C_LT, a < b ? 1.0 : 0.0)
        BIN(C_GT, a > b ? 1.0 : 0.0)
        BIN(C_LE, a <= b ? 1.0 : 0.0)
        BIN(C_GE, a >= b ? 1.0 : 0.0)
        BIN(C_EQ, a == b ? 1.0 : 0.0)
        BIN(C_NE, a != b ? 1.0 : 0.0)
        BIN(C_AND, (a != 0 && b != 0) ? 1.0 : 0.0)
        BIN(C_OR, (a != 0 || b != 0) ? 1.0 : 0.0)
        BIN(F_ATAN2, std::atan2(a, b))
        BIN(F_POW, std::pow(a, b))
        BIN(F_STEP, b >= a ? 1.0 : 0.0)
        BIN(F_MTF, (b <= 0 ? 0.0 : b >= 1 ? 1.0 : (a == 0.5 ? b : ((a - 1) * b) / ((2 * a - 1) * b - a))))
#undef BIN
        case C_SELECT: {
            const double c = st[sp - 1], b = st[sp - 2], a = st[sp - 3];
            sp -= 2;
            st[sp - 1] = a != 0 ? b : c;
            break;
        }
        case F_MIX: {
            const double t = st[sp - 1], b = st[sp - 2], a = st[sp - 3];
            sp -= 2;
            st[sp - 1] = a + (b - a) * t;
            break;
        }
        case F_CLAMP: {
            const double hi = st[sp - 1], lo = st[sp - 2], v = st[sp - 3];
            sp -= 2;
            st[sp - 1] = std::min(hi, std::max(lo, v));
            break;
        }
        case F_SMOOTHSTEP: {
            const double v = st[sp - 1], e1 = st[sp - 2], e0 = st[sp - 3];
            sp -= 2;
            double t = e1 != e0 ? (v - e0) / (e1 - e0) : (v >= e1 ? 1.0 : 0.0);
            t = std::min(1.0, std::max(0.0, t));
            st[sp - 1] = t * t * (3 - 2 * t);
            break;
        }
        case F_MIN:
        case F_MAX: {
            const int n = static_cast<int>(op.value);
            double r = st[sp - n];
            for (int k = sp - n + 1; k < sp; ++k) r = op.code == F_MIN ? std::min(r, st[k]) : std::max(r, st[k]);
            sp -= n - 1;
            st[sp - 1] = r;
            break;
        }
#define UN(CODE, EXPR) \
    case CODE: { const double a = st[sp - 1]; st[sp - 1] = (EXPR); break; }
        UN(F_ABS, std::fabs(a))
        UN(F_SQRT, a > 0 ? std::sqrt(a) : 0.0)
        UN(F_EXP, std::exp(a))
        UN(F_LN, a > 0 ? std::log(a) : -1e30)
        UN(F_LOG10, a > 0 ? std::log10(a) : -1e30)
        UN(F_LOG2, a > 0 ? std::log2(a) : -1e30)
        UN(F_SIN, std::sin(a))
        UN(F_COS, std::cos(a))
        UN(F_TAN, std::tan(a))
        UN(F_ASIN, std::asin(std::min(1.0, std::max(-1.0, a))))
        UN(F_ACOS, std::acos(std::min(1.0, std::max(-1.0, a))))
        UN(F_ATAN, std::atan(a))
        UN(F_CLAMP01, std::min(1.0, std::max(0.0, a)))
        UN(F_FLOOR, std::floor(a))
        UN(F_CEIL, std::ceil(a))
        UN(F_ROUND, std::round(a))
        UN(F_SIGN, a > 0 ? 1.0 : (a < 0 ? -1.0 : 0.0))
#undef UN
        default: break;
        }
    }
    return sp > 0 ? st[sp - 1] : 0.0;
}

}  // namespace astro
