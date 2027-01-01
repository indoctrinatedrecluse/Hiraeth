#include "behavior_script.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace wde {

namespace script_impl {

constexpr size_t kMaxTokens = 16384;
constexpr size_t kMaxAstNodes = 4096;
constexpr int kMaxParseDepth = 64;
constexpr int kMaxCallDepth = 32;
constexpr int kMaxStepsPerEvent = 20000;
constexpr size_t kMaxVariables = 128;
constexpr size_t kMaxNameLen = 32;
constexpr size_t kMaxStringLen = 1024;
constexpr size_t kMaxOverrideProps = 64;
constexpr size_t kMaxArgs = 16;

std::string format_number(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::fabs(v - std::trunc(v)) < 1e-9 && std::fabs(v) < 1e15) {
        char buf[32]{};
        std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::llround(v)));
        return buf;
    }
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

std::string pad2(int32_t v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d", v);
    return buf;
}

enum class TokKind {
    End, Newline, Number, String, Ident,
    Let, If, Else, While, Fn, Return, True, False,
    LBrace, RBrace, LParen, RParen, Comma, Semicolon,
    Plus, Minus, Star, Slash, Percent,
    Eq, EqEq, BangEq, Lt, LtEq, Gt, GtEq, AndAnd, OrOr, Bang
};

struct Token {
    TokKind kind = TokKind::End;
    int line = 1;
    double num = 0.0;
    std::string text;
};

struct ParseError {
    int line = 1;
    std::string message;
};

bool tokenize(const std::string& source, std::vector<Token>& out, ParseError& err) {
    const std::string* src_ptr = &source;
    std::string stripped;
    if (source.size() >= 3 && static_cast<unsigned char>(source[0]) == 0xEF &&
        static_cast<unsigned char>(source[1]) == 0xBB && static_cast<unsigned char>(source[2]) == 0xBF) {
        stripped = source.substr(3);
        src_ptr = &stripped;
    }
    const std::string& s = *src_ptr;
    size_t i = 0;
    int line = 1;
    auto push = [&](TokKind kind, int tok_line, std::string text = std::string(), double num = 0.0) -> bool {
        if (out.size() >= kMaxTokens) {
            err = { tok_line, "script exceeds maximum token count" };
            return false;
        }
        Token t;
        t.kind = kind;
        t.line = tok_line;
        t.text = std::move(text);
        t.num = num;
        out.push_back(std::move(t));
        return true;
    };

    while (i < s.size()) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '\n') {
            if (!push(TokKind::Newline, line)) return false;
            ++line;
            ++i;
            continue;
        }
        if (c == '#' || (c == '/' && i + 1 < s.size() && s[i + 1] == '/')) {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            const int start_line = line;
            ++i;
            std::string val;
            bool closed = false;
            while (i < s.size()) {
                char ch = s[i];
                if (ch == quote) { closed = true; ++i; break; }
                if (ch == '\n') {
                    err = { start_line, "unterminated string literal" };
                    return false;
                }
                if (ch == '\\') {
                    if (i + 1 >= s.size()) {
                        err = { start_line, "unterminated escape in string literal" };
                        return false;
                    }
                    char n = s[i + 1];
                    if (n == 'n') val.push_back('\n');
                    else if (n == 't') val.push_back('\t');
                    else if (n == 'r') val.push_back('\r');
                    else if (n == '\\' || n == '"' || n == '\'') val.push_back(n);
                    else {
                        err = { start_line, std::string("unknown escape sequence '\\") + n + "'" };
                        return false;
                    }
                    i += 2;
                    continue;
                }
                val.push_back(ch);
                if (val.size() > kMaxStringLen) {
                    err = { start_line, "string literal exceeds maximum length" };
                    return false;
                }
                ++i;
            }
            if (!closed) {
                err = { start_line, "unterminated string literal" };
                return false;
            }
            if (!push(TokKind::String, start_line, std::move(val))) return false;
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '9')) {
            const int start_line = line;
            size_t start = i;
            bool seen_dot = false;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || (!seen_dot && s[i] == '.'))) {
                if (s[i] == '.') seen_dot = true;
                ++i;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                size_t epos = i;
                ++i;
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
                if (i >= s.size() || s[i] < '0' || s[i] > '9') {
                    i = epos;
                } else {
                    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
                }
            }
            std::string lit = s.substr(start, i - start);
            errno = 0;
            char* endptr = nullptr;
            double v = std::strtod(lit.c_str(), &endptr);
            if (endptr == lit.c_str() || *endptr != '\0' || errno == ERANGE || !std::isfinite(v)) {
                err = { start_line, "invalid numeric literal '" + lit + "'" };
                return false;
            }
            if (!push(TokKind::Number, start_line, std::string(), v)) return false;
            continue;
        }
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_') {
            const int start_line = line;
            size_t start = i;
            while (i < s.size()) {
                char ch = s[i];
                bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                          (ch >= '0' && ch <= '9') || ch == '_';
                if (!ok) break;
                ++i;
            }
            std::string ident = s.substr(start, i - start);
            if (ident.size() > kMaxNameLen) {
                err = { start_line, "identifier exceeds maximum length" };
                return false;
            }
            TokKind kind = TokKind::Ident;
            if (ident == "let") kind = TokKind::Let;
            else if (ident == "if") kind = TokKind::If;
            else if (ident == "else") kind = TokKind::Else;
            else if (ident == "while") kind = TokKind::While;
            else if (ident == "fn") kind = TokKind::Fn;
            else if (ident == "return") kind = TokKind::Return;
            else if (ident == "true") kind = TokKind::True;
            else if (ident == "false") kind = TokKind::False;
            if (!push(kind, start_line, kind == TokKind::Ident ? std::move(ident) : std::string())) return false;
            continue;
        }

        auto emit_op = [&](size_t len, TokKind kind) -> bool {
            bool ok = push(kind, line);
            i += len;
            return ok;
        };
        const char n1 = (i + 1 < s.size()) ? s[i + 1] : '\0';
        if (c == '=' && n1 == '=') { if (!emit_op(2, TokKind::EqEq)) return false; continue; }
        if (c == '!' && n1 == '=') { if (!emit_op(2, TokKind::BangEq)) return false; continue; }
        if (c == '<' && n1 == '=') { if (!emit_op(2, TokKind::LtEq)) return false; continue; }
        if (c == '>' && n1 == '=') { if (!emit_op(2, TokKind::GtEq)) return false; continue; }
        if (c == '&' && n1 == '&') { if (!emit_op(2, TokKind::AndAnd)) return false; continue; }
        if (c == '|' && n1 == '|') { if (!emit_op(2, TokKind::OrOr)) return false; continue; }
        TokKind single = TokKind::End;
        switch (c) {
            case '{': single = TokKind::LBrace; break;
            case '}': single = TokKind::RBrace; break;
            case '(': single = TokKind::LParen; break;
            case ')': single = TokKind::RParen; break;
            case ',': single = TokKind::Comma; break;
            case ';': single = TokKind::Semicolon; break;
            case '+': single = TokKind::Plus; break;
            case '-': single = TokKind::Minus; break;
            case '*': single = TokKind::Star; break;
            case '/': single = TokKind::Slash; break;
            case '%': single = TokKind::Percent; break;
            case '=': single = TokKind::Eq; break;
            case '<': single = TokKind::Lt; break;
            case '>': single = TokKind::Gt; break;
            case '!': single = TokKind::Bang; break;
            default: break;
        }
        if (single == TokKind::End) {
            err = { line, std::string("unexpected character '") + c + "'" };
            return false;
        }
        if (!emit_op(1, single)) return false;
    }
    if (!push(TokKind::End, line)) return false;
    return true;
}

struct Expr {
    enum class Kind { Number, String, Bool, Var, Unary, Binary, Call };
    Kind kind = Kind::Number;
    int line = 1;
    double num = 0.0;
    std::string text;
    bool boolean = false;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
    std::vector<std::unique_ptr<Expr>> args;
};

struct Stmt {
    enum class Kind { Let, Assign, ExprStmt, If, While, Return };
    Kind kind = Kind::ExprStmt;
    int line = 1;
    std::string name;
    std::unique_ptr<Expr> expr;
    std::vector<std::unique_ptr<Stmt>> body;
    std::vector<std::unique_ptr<Stmt>> else_body;
};

struct FunctionDef {
    std::string name;
    std::vector<std::string> params;
    std::vector<std::unique_ptr<Stmt>> body;
    int line = 1;
};

}  // namespace script_impl

struct BehaviorProgramImpl {
    std::vector<std::unique_ptr<script_impl::Stmt>> top_stmts;
    std::vector<script_impl::FunctionDef> funcs;
    std::unordered_map<std::string, size_t> func_index;
};

namespace script_impl {

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {}

    bool parse(BehaviorProgramImpl& prog) {
        skip_seps();
        while (!at_end()) {
            if (check(TokKind::Fn)) {
                if (!parse_function(prog)) return false;
            } else {
                auto s = parse_stmt();
                if (!s) return false;
                prog.top_stmts.push_back(std::move(s));
            }
            if (check(TokKind::Newline) || check(TokKind::Semicolon)) {
                skip_seps();
            } else if (!at_end()) {
                return fail_here("expected new line or ';' after statement");
            }
        }
        return true;
    }

    const ParseError& error() const { return error_; }

private:
    const Token& peek(size_t offset = 0) const {
        size_t idx = pos_ + offset;
        if (idx >= tokens_.size()) idx = tokens_.size() - 1;
        return tokens_[idx];
    }
    bool check(TokKind k) const { return peek().kind == k; }
    bool at_end() const { return check(TokKind::End); }
    bool match(TokKind k) {
        if (!check(k)) return false;
        ++pos_;
        return true;
    }
    bool expect(TokKind k, const char* what) {
        if (!match(k)) return fail_here(std::string("expected ") + what);
        return true;
    }
    bool fail_here(std::string msg) {
        if (error_.message.empty()) {
            error_.line = peek().line;
            error_.message = std::move(msg);
        }
        return false;
    }
    bool fail_at(int line, std::string msg) {
        if (error_.message.empty()) {
            error_.line = line;
            error_.message = std::move(msg);
        }
        return false;
    }
    void skip_seps() {
        while (check(TokKind::Newline) || check(TokKind::Semicolon)) ++pos_;
    }

    std::unique_ptr<Expr> make_expr(Expr::Kind kind, int line) {
        if (++node_count_ > kMaxAstNodes) {
            fail_at(line, "script exceeds maximum syntax complexity");
            return nullptr;
        }
        auto e = std::make_unique<Expr>();
        e->kind = kind;
        e->line = line;
        return e;
    }
    std::unique_ptr<Stmt> make_stmt(Stmt::Kind kind, int line) {
        if (++node_count_ > kMaxAstNodes) {
            fail_at(line, "script exceeds maximum syntax complexity");
            return nullptr;
        }
        auto s = std::make_unique<Stmt>();
        s->kind = kind;
        s->line = line;
        return s;
    }

    bool parse_function(BehaviorProgramImpl& prog) {
        const int line = peek().line;
        match(TokKind::Fn);
        if (!check(TokKind::Ident)) return fail_here("expected function name after 'fn'");
        std::string name = peek().text;
        ++pos_;
        if (!expect(TokKind::LParen, "'(' after function name")) return false;
        std::vector<std::string> params;
        if (!check(TokKind::RParen)) {
            while (true) {
                if (!check(TokKind::Ident)) return fail_here("expected parameter name");
                std::string p = peek().text;
                ++pos_;
                if (std::find(params.begin(), params.end(), p) != params.end()) {
                    return fail_at(line, "duplicate parameter '" + p + "'");
                }
                params.push_back(std::move(p));
                if (params.size() > kMaxArgs) return fail_at(line, "too many function parameters");
                if (match(TokKind::Comma)) continue;
                break;
            }
        }
        if (!expect(TokKind::RParen, "')' after parameters")) return false;
        FunctionDef fn;
        fn.name = name;
        fn.params = std::move(params);
        fn.line = line;
        if (!parse_block(fn.body)) return false;
        if (prog.func_index.find(name) != prog.func_index.end()) {
            return fail_at(line, "duplicate function '" + name + "'");
        }
        prog.func_index[name] = prog.funcs.size();
        prog.funcs.push_back(std::move(fn));
        return true;
    }

    bool parse_block(std::vector<std::unique_ptr<Stmt>>& out) {
        if (!expect(TokKind::LBrace, "'{'")) return false;
        skip_seps();
        while (!check(TokKind::RBrace)) {
            if (at_end()) return fail_here("expected '}'");
            auto s = parse_stmt();
            if (!s) return false;
            out.push_back(std::move(s));
            if (check(TokKind::RBrace)) break;
            if (check(TokKind::Newline) || check(TokKind::Semicolon)) {
                skip_seps();
            } else {
                return fail_here("expected new line, ';' or '}' after statement");
            }
        }
        if (!expect(TokKind::RBrace, "'}'")) return false;
        return true;
    }

    std::unique_ptr<Stmt> parse_if_tail(int line) {
        auto s = make_stmt(Stmt::Kind::If, line);
        if (!s) return nullptr;
        s->expr = parse_expr();
        if (!s->expr) return nullptr;
        if (!parse_block(s->body)) return nullptr;
        const size_t saved = pos_;
        while (check(TokKind::Newline)) ++pos_;
        if (match(TokKind::Else)) {
            if (match(TokKind::If)) {
                auto nested = parse_if_tail(peek().line);
                if (!nested) return nullptr;
                s->else_body.push_back(std::move(nested));
            } else {
                if (!parse_block(s->else_body)) return nullptr;
            }
        } else {
            pos_ = saved;
        }
        return s;
    }

    std::unique_ptr<Stmt> parse_stmt() {
        if (check(TokKind::Fn)) {
            fail_here("function declarations must be at top level");
            return nullptr;
        }
        if (match(TokKind::Let)) {
            const int line = peek().line;
            if (!check(TokKind::Ident)) { fail_here("expected variable name after 'let'"); return nullptr; }
            std::string name = peek().text;
            ++pos_;
            if (!expect(TokKind::Eq, "'=' after variable name")) return nullptr;
            auto s = make_stmt(Stmt::Kind::Let, line);
            if (!s) return nullptr;
            s->name = std::move(name);
            s->expr = parse_expr();
            if (!s->expr) return nullptr;
            return s;
        }
        if (match(TokKind::If)) {
            return parse_if_tail(peek().line);
        }
        if (match(TokKind::While)) {
            const int line = peek().line;
            auto s = make_stmt(Stmt::Kind::While, line);
            if (!s) return nullptr;
            s->expr = parse_expr();
            if (!s->expr) return nullptr;
            if (!parse_block(s->body)) return nullptr;
            return s;
        }
        if (match(TokKind::Return)) {
            const int line = peek().line;
            auto s = make_stmt(Stmt::Kind::Return, line);
            if (!s) return nullptr;
            if (!check(TokKind::Newline) && !check(TokKind::Semicolon) && !check(TokKind::RBrace) && !at_end()) {
                s->expr = parse_expr();
                if (!s->expr) return nullptr;
            }
            return s;
        }
        if (check(TokKind::Ident) && peek(1).kind == TokKind::Eq) {
            const int line = peek().line;
            std::string name = peek().text;
            pos_ += 2;
            auto s = make_stmt(Stmt::Kind::Assign, line);
            if (!s) return nullptr;
            s->name = std::move(name);
            s->expr = parse_expr();
            if (!s->expr) return nullptr;
            return s;
        }
        const int line = peek().line;
        auto s = make_stmt(Stmt::Kind::ExprStmt, line);
        if (!s) return nullptr;
        s->expr = parse_expr();
        if (!s->expr) return nullptr;
        return s;
    }

    std::unique_ptr<Expr> parse_expr() {
        if (++expr_depth_ > kMaxParseDepth) {
            fail_here("expression nesting too deep");
            --expr_depth_;
            return nullptr;
        }
        auto e = parse_or();
        --expr_depth_;
        return e;
    }
    std::unique_ptr<Expr> parse_or() {
        auto left = parse_and();
        if (!left) return nullptr;
        while (match(TokKind::OrOr)) {
            const int line = left->line;
            auto right = parse_and();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = "||";
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_and() {
        auto left = parse_equality();
        if (!left) return nullptr;
        while (match(TokKind::AndAnd)) {
            const int line = left->line;
            auto right = parse_equality();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = "&&";
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_equality() {
        auto left = parse_comparison();
        if (!left) return nullptr;
        while (check(TokKind::EqEq) || check(TokKind::BangEq)) {
            const int line = peek().line;
            std::string op = check(TokKind::EqEq) ? "==" : "!=";
            ++pos_;
            auto right = parse_comparison();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = std::move(op);
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_comparison() {
        auto left = parse_term();
        if (!left) return nullptr;
        while (check(TokKind::Lt) || check(TokKind::LtEq) || check(TokKind::Gt) || check(TokKind::GtEq)) {
            const int line = peek().line;
            std::string op;
            switch (peek().kind) {
                case TokKind::Lt: op = "<"; break;
                case TokKind::LtEq: op = "<="; break;
                case TokKind::Gt: op = ">"; break;
                default: op = ">="; break;
            }
            ++pos_;
            auto right = parse_term();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = std::move(op);
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_term() {
        auto left = parse_factor();
        if (!left) return nullptr;
        while (check(TokKind::Plus) || check(TokKind::Minus)) {
            const int line = peek().line;
            std::string op = check(TokKind::Plus) ? "+" : "-";
            ++pos_;
            auto right = parse_factor();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = std::move(op);
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_factor() {
        auto left = parse_unary();
        if (!left) return nullptr;
        while (check(TokKind::Star) || check(TokKind::Slash) || check(TokKind::Percent)) {
            const int line = peek().line;
            std::string op = check(TokKind::Star) ? "*" : (check(TokKind::Slash) ? "/" : "%");
            ++pos_;
            auto right = parse_unary();
            if (!right) return nullptr;
            auto e = make_expr(Expr::Kind::Binary, line);
            if (!e) return nullptr;
            e->text = std::move(op);
            e->left = std::move(left);
            e->right = std::move(right);
            left = std::move(e);
        }
        return left;
    }
    std::unique_ptr<Expr> parse_unary() {
        if (check(TokKind::Bang) || check(TokKind::Minus)) {
            if (++unary_depth_ > kMaxParseDepth) {
                fail_here("expression nesting too deep");
                --unary_depth_;
                return nullptr;
            }
            const int line = peek().line;
            std::string op = check(TokKind::Bang) ? "!" : "-";
            ++pos_;
            auto operand = parse_unary();
            --unary_depth_;
            if (!operand) return nullptr;
            auto e = make_expr(Expr::Kind::Unary, line);
            if (!e) return nullptr;
            e->text = std::move(op);
            e->left = std::move(operand);
            return e;
        }
        return parse_primary();
    }
    std::unique_ptr<Expr> parse_primary() {
        const int line = peek().line;
        if (match(TokKind::Number)) {
            auto e = make_expr(Expr::Kind::Number, line);
            if (!e) return nullptr;
            e->num = tokens_[pos_ - 1].num;
            return e;
        }
        if (match(TokKind::String)) {
            auto e = make_expr(Expr::Kind::String, line);
            if (!e) return nullptr;
            e->text = tokens_[pos_ - 1].text;
            return e;
        }
        if (match(TokKind::True) || match(TokKind::False)) {
            auto e = make_expr(Expr::Kind::Bool, line);
            if (!e) return nullptr;
            e->boolean = (tokens_[pos_ - 1].kind == TokKind::True);
            return e;
        }
        if (match(TokKind::Ident)) {
            std::string name = tokens_[pos_ - 1].text;
            if (match(TokKind::LParen)) {
                auto e = make_expr(Expr::Kind::Call, line);
                if (!e) return nullptr;
                e->text = std::move(name);
                if (!check(TokKind::RParen)) {
                    while (true) {
                        auto arg = parse_expr();
                        if (!arg) return nullptr;
                        e->args.push_back(std::move(arg));
                        if (e->args.size() > kMaxArgs) {
                            fail_at(line, "too many call arguments");
                            return nullptr;
                        }
                        if (match(TokKind::Comma)) continue;
                        break;
                    }
                }
                if (!expect(TokKind::RParen, "')' after arguments")) return nullptr;
                return e;
            }
            auto e = make_expr(Expr::Kind::Var, line);
            if (!e) return nullptr;
            e->text = std::move(name);
            return e;
        }
        if (match(TokKind::LParen)) {
            auto e = parse_expr();
            if (!e) return nullptr;
            if (!expect(TokKind::RParen, "')'")) return nullptr;
            return e;
        }
        fail_here("expected expression");
        return nullptr;
    }

    std::vector<Token> tokens_;
    size_t pos_ = 0;
    size_t node_count_ = 0;
    int expr_depth_ = 0;
    int unary_depth_ = 0;
    ParseError error_;
};

struct Scope {
    std::unordered_map<std::string, BehaviorValue> vars;
};

struct ExecState {
    const BehaviorProgramImpl& prog;
    BehaviorContext& ctx;
    int steps = 0;
    int call_depth = 0;
    bool has_return = false;
    BehaviorValue return_value;
    std::vector<Scope> scopes;
    std::string error;

    ExecState(const BehaviorProgramImpl& p, BehaviorContext& c) : prog(p), ctx(c) {}

    bool fail(std::string msg) {
        if (error.empty()) error = std::move(msg);
        return false;
    }
    bool step() {
        if (++steps > kMaxStepsPerEvent) return fail("script step limit exceeded (possible infinite loop)");
        return true;
    }

    BehaviorValue* find_var(const std::string& name) {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto found = it->vars.find(name);
            if (found != it->vars.end()) return &found->second;
        }
        auto g = ctx.vars.find(name);
        if (g != ctx.vars.end()) return &g->second;
        return nullptr;
    }
    bool var_limit_reached(const std::string& name) {
        if (find_var(name) != nullptr) return false;
        size_t count = ctx.vars.size();
        for (const auto& sc : scopes) count += sc.vars.size();
        return count >= kMaxVariables;
    }
    bool declare_var(const std::string& name, const BehaviorValue& v) {
        if (var_limit_reached(name)) return fail("variable limit reached");
        if (scopes.empty()) ctx.vars[name] = v;
        else scopes.back().vars[name] = v;
        return true;
    }
    bool assign_var(const std::string& name, const BehaviorValue& v) {
        if (BehaviorValue* existing = find_var(name)) {
            *existing = v;
            return true;
        }
        return declare_var(name, v);
    }

    bool eval(const Expr* e, BehaviorValue& out) {
        if (!e) { out = BehaviorValue::make_number(0); return true; }
        if (!step()) return false;
        switch (e->kind) {
            case Expr::Kind::Number:
                out = BehaviorValue::make_number(e->num);
                return true;
            case Expr::Kind::String:
                out = BehaviorValue::make_string(e->text);
                return true;
            case Expr::Kind::Bool:
                out = BehaviorValue::make_bool(e->boolean);
                return true;
            case Expr::Kind::Var: {
                const BehaviorValue* v = find_var(e->text);
                if (!v) return fail("undefined variable '" + e->text + "'");
                out = *v;
                return true;
            }
            case Expr::Kind::Unary: {
                BehaviorValue inner;
                if (!eval(e->left.get(), inner)) return false;
                if (e->text == "!") out = BehaviorValue::make_bool(!inner.as_bool());
                else out = BehaviorValue::make_number(-inner.as_number());
                return true;
            }
            case Expr::Kind::Binary: {
                if (e->text == "&&" || e->text == "||") {
                    BehaviorValue left;
                    if (!eval(e->left.get(), left)) return false;
                    const bool lv = left.as_bool();
                    if (e->text == "&&" && !lv) { out = BehaviorValue::make_bool(false); return true; }
                    if (e->text == "||" && lv) { out = BehaviorValue::make_bool(true); return true; }
                    BehaviorValue right;
                    if (!eval(e->right.get(), right)) return false;
                    out = BehaviorValue::make_bool(right.as_bool());
                    return true;
                }
                BehaviorValue a, b;
                if (!eval(e->left.get(), a)) return false;
                if (!eval(e->right.get(), b)) return false;
                const std::string& op = e->text;
                if (op == "+") {
                    if (a.type == BehaviorType::String || b.type == BehaviorType::String) {
                        out = BehaviorValue::make_string(a.as_string() + b.as_string());
                    } else {
                        out = BehaviorValue::make_number(a.as_number() + b.as_number());
                    }
                    return true;
                }
                if (op == "-") { out = BehaviorValue::make_number(a.as_number() - b.as_number()); return true; }
                if (op == "*") { out = BehaviorValue::make_number(a.as_number() * b.as_number()); return true; }
                if (op == "/") {
                    const double d = b.as_number();
                    out = BehaviorValue::make_number(d == 0.0 ? 0.0 : a.as_number() / d);
                    return true;
                }
                if (op == "%") {
                    const double d = b.as_number();
                    out = BehaviorValue::make_number(d == 0.0 ? 0.0 : std::fmod(a.as_number(), d));
                    return true;
                }
                if (op == "==" || op == "!=") {
                    bool equal = false;
                    if (a.type == BehaviorType::String && b.type == BehaviorType::String) equal = (a.str == b.str);
                    else equal = (a.as_number() == b.as_number());
                    out = BehaviorValue::make_bool(op == "==" ? equal : !equal);
                    return true;
                }
                if (op == "<" || op == "<=" || op == ">" || op == ">=") {
                    bool result = false;
                    if (a.type == BehaviorType::String && b.type == BehaviorType::String) {
                        if (op == "<") result = a.str < b.str;
                        else if (op == "<=") result = a.str <= b.str;
                        else if (op == ">") result = a.str > b.str;
                        else result = a.str >= b.str;
                    } else {
                        const double av = a.as_number(), bv = b.as_number();
                        if (op == "<") result = av < bv;
                        else if (op == "<=") result = av <= bv;
                        else if (op == ">") result = av > bv;
                        else result = av >= bv;
                    }
                    out = BehaviorValue::make_bool(result);
                    return true;
                }
                return fail("unknown operator '" + op + "'");
            }
            case Expr::Kind::Call: {
                std::vector<BehaviorValue> args;
                args.reserve(e->args.size());
                for (const auto& arg_expr : e->args) {
                    BehaviorValue v;
                    if (!eval(arg_expr.get(), v)) return false;
                    args.push_back(std::move(v));
                }
                return call(e->text, args, out);
            }
        }
        return fail("invalid expression");
    }

    bool call_user(const FunctionDef& fn, const std::vector<BehaviorValue>& args, BehaviorValue& out) {
        if (call_depth >= kMaxCallDepth) return fail("script recursion limit exceeded");
        Scope scope;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            scope.vars[fn.params[i]] = (i < args.size()) ? args[i] : BehaviorValue::make_number(0);
        }
        scopes.push_back(std::move(scope));
        ++call_depth;
        const bool saved_return = has_return;
        const BehaviorValue saved_value = return_value;
        has_return = false;
        return_value = BehaviorValue::make_number(0);
        bool ok = true;
        for (const auto& stmt : fn.body) {
            if (!step()) { ok = false; break; }
            if (!exec_stmt(*stmt)) { ok = false; break; }
            if (has_return) break;
        }
        out = has_return ? return_value : BehaviorValue::make_number(0);
        has_return = saved_return;
        return_value = saved_value;
        --call_depth;
        scopes.pop_back();
        return ok;
    }

    bool call(const std::string& name, const std::vector<BehaviorValue>& args, BehaviorValue& out) {
        auto found = prog.func_index.find(name);
        if (found != prog.func_index.end()) {
            return call_user(prog.funcs[found->second], args, out);
        }
        return call_builtin(name, args, out);
    }

    bool check_args(const std::string& name, const std::vector<BehaviorValue>& args, size_t min_args, size_t max_args) {
        if (args.size() < min_args || args.size() > max_args) {
            return fail("function '" + name + "' expects " + std::to_string(min_args) +
                        (min_args == max_args ? "" : ".." + std::to_string(max_args)) +
                        " argument(s), got " + std::to_string(args.size()));
        }
        return true;
    }

    bool element_exists(const std::string& id) const {
        if (!ctx.manifest || id.empty()) return false;
        for (const auto& el : ctx.manifest->elements) {
            if (!el.ignored && el.id == id) return true;
        }
        return false;
    }
    BehaviorOverride* ensure_override(const std::string& id) {
        if (!element_exists(id)) return nullptr;
        return &ctx.overrides[id];
    }
    bool set_prop_numeric(const std::string& id, const std::string& prop, double value) {
        if (prop.empty() || prop.size() > kMaxNameLen) return false;
        BehaviorOverride* ov = ensure_override(id);
        if (!ov) return false;
        if (ov->props.find(prop) == ov->props.end() && ov->props.size() >= kMaxOverrideProps) return false;
        ov->props[prop] = BehaviorValue::make_number(value);
        return true;
    }
    bool set_prop_any(const std::string& id, const std::string& prop, const BehaviorValue& value) {
        if (prop.empty() || prop.size() > kMaxNameLen) return false;
        if (prop == "visible") {
            BehaviorOverride* ov = ensure_override(id);
            if (!ov) return false;
            ov->visible = value.as_bool();
            return true;
        }
        if (prop == "text") {
            BehaviorOverride* ov = ensure_override(id);
            if (!ov) return false;
            if (ov->props.find(prop) == ov->props.end() && ov->props.size() >= kMaxOverrideProps) return false;
            ov->props[prop] = BehaviorValue::make_string(truncate_utf8_bytes(value.as_string(), kMaxTextLen));
            return true;
        }
        if (value.type == BehaviorType::String) {
            BehaviorOverride* ov = ensure_override(id);
            if (!ov) return false;
            if (ov->props.find(prop) == ov->props.end() && ov->props.size() >= kMaxOverrideProps) return false;
            ov->props[prop] = value;
            return true;
        }
        return set_prop_numeric(id, prop, value.as_number());
    }
    void note_denied() {
        if (!ctx.denied_attempts) return;
        constexpr uint32_t kMaxDenied = 999999u;
        if (*ctx.denied_attempts < kMaxDenied) ++(*ctx.denied_attempts);
    }
    bool cap_granted(uint32_t bit) const {
        return ctx.manifest && (ctx.manifest->granted_caps & bit) != 0u;
    }

    bool call_builtin(const std::string& name, const std::vector<BehaviorValue>& args, BehaviorValue& out) {
        if (name == "set_text") {
            if (!check_args(name, args, 2, 2)) return false;
            const std::string id = args[0].as_string();
            auto* ov = ensure_override(id);
            if (!ov) { out = BehaviorValue::make_bool(false); return true; }
            ov->props["text"] = BehaviorValue::make_string(truncate_utf8_bytes(args[1].as_string(), kMaxTextLen));
            out = BehaviorValue::make_bool(true);
            return true;
        }
        if (name == "set_visible") {
            if (!check_args(name, args, 2, 2)) return false;
            auto* ov = ensure_override(args[0].as_string());
            if (!ov) { out = BehaviorValue::make_bool(false); return true; }
            ov->visible = args[1].as_bool();
            out = BehaviorValue::make_bool(true);
            return true;
        }
        if (name == "set_opacity") {
            if (!check_args(name, args, 2, 2)) return false;
            out = BehaviorValue::make_bool(set_prop_numeric(args[0].as_string(), "opacity",
                                                             std::clamp(args[1].as_number(), 0.0, 1.0)));
            return true;
        }
        if (name == "set_value") {
            if (!check_args(name, args, 2, 2)) return false;
            out = BehaviorValue::make_bool(set_prop_numeric(args[0].as_string(), "value",
                                                             std::clamp(args[1].as_number(), 0.0, 100.0)));
            return true;
        }
        if (name == "set_pos") {
            if (!check_args(name, args, 3, 3)) return false;
            const std::string id = args[0].as_string();
            const bool okx = set_prop_numeric(id, "x", args[1].as_number());
            const bool oky = set_prop_numeric(id, "y", args[2].as_number());
            out = BehaviorValue::make_bool(okx && oky);
            return true;
        }
        if (name == "set_size") {
            if (!check_args(name, args, 3, 3)) return false;
            const std::string id = args[0].as_string();
            const bool okw = set_prop_numeric(id, "w", args[1].as_number());
            const bool okh = set_prop_numeric(id, "h", args[2].as_number());
            out = BehaviorValue::make_bool(okw && okh);
            return true;
        }
        if (name == "set_prop") {
            if (!check_args(name, args, 3, 3)) return false;
            out = BehaviorValue::make_bool(set_prop_any(args[0].as_string(), args[1].as_string(), args[2]));
            return true;
        }
        if (name == "set_color" || name == "set_color1") {
            if (!check_args(name, args, 4, 5)) return false;
            const std::string id = args[0].as_string();
            const bool second = (name == "set_color1");
            const char* suffix = second ? "1" : "";
            const std::string kr = std::string("r") + suffix;
            const std::string kg = std::string("g") + suffix;
            const std::string kb = std::string("b") + suffix;
            const std::string ka = std::string("a") + suffix;
            const double r = std::clamp(args[1].as_number(), 0.0, 1.0);
            const double g = std::clamp(args[2].as_number(), 0.0, 1.0);
            const double b = std::clamp(args[3].as_number(), 0.0, 1.0);
            const double a = std::clamp(args.size() >= 5 ? args[4].as_number() : 1.0, 0.0, 1.0);
            const bool ok = set_prop_numeric(id, kr, r) && set_prop_numeric(id, kg, g) &&
                            set_prop_numeric(id, kb, b) && set_prop_numeric(id, ka, a);
            out = BehaviorValue::make_bool(ok);
            return true;
        }
        if (name == "get_var") {
            if (!check_args(name, args, 1, 2)) return false;
            const std::string key = args[0].as_string();
            auto found = ctx.vars.find(key);
            if (found != ctx.vars.end()) out = found->second;
            else if (args.size() >= 2) out = args[1];
            else out = BehaviorValue::make_number(0);
            return true;
        }
        if (name == "set_var") {
            if (!check_args(name, args, 2, 2)) return false;
            const std::string key = args[0].as_string();
            if (key.empty() || key.size() > kMaxNameLen) { out = BehaviorValue::make_bool(false); return true; }
            if (ctx.vars.find(key) == ctx.vars.end() && ctx.vars.size() >= kMaxVariables) {
                out = BehaviorValue::make_bool(false);
                return true;
            }
            ctx.vars[key] = args[1];
            out = BehaviorValue::make_bool(true);
            return true;
        }
        if (name == "get") {
            if (!check_args(name, args, 1, 1)) return false;
            const std::string key = args[0].as_string();
            const BehaviorData& d = ctx.data;
            if (key == "network.ip" || key == "network.status" || key == "process.exec") {
                note_denied();
                out = BehaviorValue::make_string("");
                return true;
            }
            if (key == "time" || key == "date" || key == "theme") {
                if (!cap_granted(kCapClock)) {
                    note_denied();
                    out = BehaviorValue::make_string("");
                    return true;
                }
                if (key == "time") out = BehaviorValue::make_string(pad2(d.hour) + ":" + pad2(d.minute) + ":" + pad2(d.second));
                else if (key == "date") out = BehaviorValue::make_string(std::to_string(d.year) + "-" + pad2(d.month) + "-" + pad2(d.day));
                else out = BehaviorValue::make_string(d.dark_mode ? "dark" : "light");
                return true;
            }
            if (key == "hour" || key == "minute" || key == "second" || key == "year" ||
                key == "month" || key == "day" || key == "dark") {
                if (!cap_granted(kCapClock)) { note_denied(); out = BehaviorValue::make_number(0); return true; }
                if (key == "hour") out = BehaviorValue::make_number(d.hour);
                else if (key == "minute") out = BehaviorValue::make_number(d.minute);
                else if (key == "second") out = BehaviorValue::make_number(d.second);
                else if (key == "year") out = BehaviorValue::make_number(d.year);
                else if (key == "month") out = BehaviorValue::make_number(d.month);
                else if (key == "day") out = BehaviorValue::make_number(d.day);
                else out = BehaviorValue::make_number(d.dark_mode ? 1 : 0);
                return true;
            }
            if (key == "cpu" || key == "ram" || key == "ram_used" || key == "ram_total" ||
                key == "net_down" || key == "net_up") {
                if (!cap_granted(kCapSystemMetrics)) { note_denied(); out = BehaviorValue::make_number(0); return true; }
                if (key == "cpu") out = BehaviorValue::make_number(d.cpu_pct);
                else if (key == "ram") out = BehaviorValue::make_number(d.ram_pct);
                else if (key == "ram_used") out = BehaviorValue::make_number(d.ram_used_mb);
                else if (key == "ram_total") out = BehaviorValue::make_number(d.ram_total_mb);
                else if (key == "net_down") out = BehaviorValue::make_number(d.net_down_kbps);
                else out = BehaviorValue::make_number(d.net_up_kbps);
                return true;
            }
            if (key == "battery" || key == "battery_charging" || key == "has_battery") {
                if (!cap_granted(kCapBattery)) { note_denied(); out = BehaviorValue::make_number(0); return true; }
                if (key == "battery") out = BehaviorValue::make_number(d.battery_pct);
                else if (key == "battery_charging") out = BehaviorValue::make_number(d.battery_charging);
                else out = BehaviorValue::make_number(d.has_battery);
                return true;
            }
            out = BehaviorValue::make_number(0);
            return true;
        }
        if (name == "now") {
            if (!check_args(name, args, 0, 0)) return false;
            if (!cap_granted(kCapClock)) {
                note_denied();
                out = BehaviorValue::make_number(0);
                return true;
            }
            out = BehaviorValue::make_number(static_cast<double>(ctx.now_ms));
            return true;
        }
        if (name == "min" || name == "max") {
            if (!check_args(name, args, 1, kMaxArgs)) return false;
            double v = args[0].as_number();
            for (size_t i = 1; i < args.size(); ++i) {
                const double x = args[i].as_number();
                v = (name == "min") ? std::min(v, x) : std::max(v, x);
            }
            out = BehaviorValue::make_number(v);
            return true;
        }
        if (name == "clamp") {
            if (!check_args(name, args, 3, 3)) return false;
            double lo = args[1].as_number(), hi = args[2].as_number();
            if (lo > hi) std::swap(lo, hi);
            out = BehaviorValue::make_number(std::clamp(args[0].as_number(), lo, hi));
            return true;
        }
        if (name == "abs" || name == "floor" || name == "round" || name == "ceil" || name == "sqrt" || name == "sin" || name == "cos") {
            if (!check_args(name, args, 1, 1)) return false;
            const double x = args[0].as_number();
            double v = 0.0;
            if (name == "abs") v = std::fabs(x);
            else if (name == "floor") v = std::floor(x);
            else if (name == "round") v = std::round(x);
            else if (name == "ceil") v = std::ceil(x);
            else if (name == "sqrt") v = std::sqrt(std::max(0.0, x));
            else if (name == "sin") v = std::sin(x);
            else v = std::cos(x);
            out = BehaviorValue::make_number(v);
            return true;
        }
        if (name == "pow") {
            if (!check_args(name, args, 2, 2)) return false;
            out = BehaviorValue::make_number(std::pow(args[0].as_number(), args[1].as_number()));
            return true;
        }
        if (name == "lerp") {
            if (!check_args(name, args, 3, 3)) return false;
            const double a = args[0].as_number(), b = args[1].as_number(), t = args[2].as_number();
            out = BehaviorValue::make_number(a + (b - a) * t);
            return true;
        }
        if (name == "str") {
            if (!check_args(name, args, 1, 1)) return false;
            out = BehaviorValue::make_string(args[0].as_string());
            return true;
        }
        if (name == "num") {
            if (!check_args(name, args, 1, 1)) return false;
            out = BehaviorValue::make_number(args[0].as_number());
            return true;
        }
        if (name == "len") {
            if (!check_args(name, args, 1, 1)) return false;
            out = BehaviorValue::make_number(static_cast<double>(args[0].as_string().size()));
            return true;
        }
        return fail("unknown function '" + name + "'");
    }

    bool exec_stmt(const Stmt& s) {
        switch (s.kind) {
            case Stmt::Kind::Let: {
                BehaviorValue v;
                if (!eval(s.expr.get(), v)) return false;
                return declare_var(s.name, v);
            }
            case Stmt::Kind::Assign: {
                BehaviorValue v;
                if (!eval(s.expr.get(), v)) return false;
                if (var_limit_reached(s.name)) return fail("variable limit reached");
                return assign_var(s.name, v);
            }
            case Stmt::Kind::ExprStmt: {
                BehaviorValue ignored;
                return eval(s.expr.get(), ignored);
            }
            case Stmt::Kind::If: {
                BehaviorValue cond;
                if (!eval(s.expr.get(), cond)) return false;
                if (cond.as_bool()) return exec_block(s.body, true);
                if (!s.else_body.empty()) return exec_block(s.else_body, true);
                return true;
            }
            case Stmt::Kind::While: {
                while (true) {
                    if (!step()) return false;
                    BehaviorValue cond;
                    if (!eval(s.expr.get(), cond)) return false;
                    if (!cond.as_bool()) break;
                    if (!exec_block(s.body, true)) return false;
                    if (has_return) break;
                }
                return true;
            }
            case Stmt::Kind::Return: {
                if (scopes.empty()) return fail("return outside function");
                if (s.expr) {
                    if (!eval(s.expr.get(), return_value)) return false;
                } else {
                    return_value = BehaviorValue::make_number(0);
                }
                has_return = true;
                return true;
            }
        }
        return fail("invalid statement");
    }

    bool exec_block(const std::vector<std::unique_ptr<Stmt>>& stmts, bool push_scope) {
        if (push_scope) scopes.emplace_back();
        bool ok = true;
        for (const auto& s : stmts) {
            if (!step()) { ok = false; break; }
            if (!exec_stmt(*s)) { ok = false; break; }
            if (has_return) break;
        }
        if (push_scope) scopes.pop_back();
        return ok;
    }
};

}  // namespace script_impl

BehaviorValue BehaviorValue::make_number(double v) {
    BehaviorValue out;
    out.type = BehaviorType::Number;
    out.number = std::isfinite(v) ? v : 0.0;
    return out;
}
BehaviorValue BehaviorValue::make_string(std::string v) {
    if (v.size() > script_impl::kMaxStringLen) v = truncate_utf8_bytes(v, script_impl::kMaxStringLen);
    BehaviorValue out;
    out.type = BehaviorType::String;
    out.str = std::move(v);
    return out;
}
BehaviorValue BehaviorValue::make_bool(bool v) {
    BehaviorValue out;
    out.type = BehaviorType::Bool;
    out.boolean = v;
    return out;
}
double BehaviorValue::as_number() const {
    if (type == BehaviorType::Number) return number;
    if (type == BehaviorType::Bool) return boolean ? 1.0 : 0.0;
    if (str.empty()) return 0.0;
    errno = 0;
    char* end = nullptr;
    const double v = std::strtod(str.c_str(), &end);
    if (end == str.c_str()) return 0.0;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    if (*end != '\0' || !std::isfinite(v)) return 0.0;
    return v;
}
bool BehaviorValue::as_bool() const {
    if (type == BehaviorType::Bool) return boolean;
    if (type == BehaviorType::Number) return std::fabs(number) > 1e-12;
    return !str.empty();
}
std::string BehaviorValue::as_string() const {
    if (type == BehaviorType::String) return str;
    if (type == BehaviorType::Bool) return boolean ? "true" : "false";
    return script_impl::format_number(number);
}

std::string truncate_utf8_bytes(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) --n;
    return s.substr(0, n);
}

bool compile_behavior_script(const std::string& source, BehaviorProgram& out_program, std::string& error_out) {
    out_program.impl.reset();
    error_out.clear();
    if (source.size() > kMaxScriptBytes) {
        error_out = "script exceeds maximum size of " + std::to_string(kMaxScriptBytes) + " bytes";
        return false;
    }
    std::vector<script_impl::Token> tokens;
    script_impl::ParseError perr;
    if (!script_impl::tokenize(source, tokens, perr)) {
        error_out = "line " + std::to_string(perr.line) + ": " + perr.message;
        return false;
    }
    auto impl = std::make_shared<BehaviorProgramImpl>();
    script_impl::Parser parser(std::move(tokens));
    if (!parser.parse(*impl)) {
        const auto& e = parser.error();
        error_out = "line " + std::to_string(e.line) + ": " + e.message;
        return false;
    }
    out_program.impl = std::move(impl);
    return true;
}

void reset_behavior_context(BehaviorContext& ctx, const PluginManifest* manifest, uint32_t* denied_attempts) {
    ctx = BehaviorContext{};
    ctx.manifest = manifest;
    ctx.denied_attempts = denied_attempts;
}

const BehaviorOverride* find_behavior_override(const BehaviorContext& ctx, const std::string& element_id) {
    if (element_id.empty()) return nullptr;
    auto found = ctx.overrides.find(element_id);
    return found == ctx.overrides.end() ? nullptr : &found->second;
}

bool run_behavior_handler(const BehaviorProgram& program, BehaviorContext& ctx,
                          const std::string& handler_name, const std::vector<BehaviorValue>& args) {
    if (!program.impl) {
        ctx.last_error = "behavior program is not compiled";
        return false;
    }
    ctx.last_error.clear();
    script_impl::ExecState st(*program.impl, ctx);
    if (!ctx.initialized) {
        // Snapshot so a failed top-level init can be retried without leaking partial state.
        auto saved_vars = ctx.vars;
        auto saved_overrides = ctx.overrides;
        if (!st.exec_block(program.impl->top_stmts, false)) {
            ctx.vars = std::move(saved_vars);
            ctx.overrides = std::move(saved_overrides);
            ctx.initialized = false;
            ctx.last_error = "script error (init): " + st.error;
            return false;
        }
        ctx.initialized = true;
    }
    auto found = program.impl->func_index.find(handler_name);
    if (found == program.impl->func_index.end()) return true;
    BehaviorValue result;
    if (!st.call_user(program.impl->funcs[found->second], args, result)) {
        ctx.last_error = "script error (" + handler_name + "): " + st.error;
        return false;
    }
    return true;
}

}  // namespace wde
