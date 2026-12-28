#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NAME_MAX 64
#define MAX_PARAMS 64
#define MAX_SCOPES 128
#define MAX_CALL_DEPTH 1000

#define EXIT_OK 0
#define EXIT_USAGE 1
#define EXIT_BAD_CODE 2
#define EXIT_RUNTIME 3
#define EXIT_FILE 4

// Arena memory: every block is tracked and freed once at process exit.

typedef struct MemBlock {
    void *ptr;
    struct MemBlock *next;
} MemBlock;

static MemBlock *mem_blocks = NULL;

static void *alloc_mem(size_t size) {
    void *ptr = calloc(1, size);
    MemBlock *block = (MemBlock *)malloc(sizeof(MemBlock));
    if (ptr == NULL || block == NULL) {
        fprintf(stderr, "Out of memory.\n");
        exit(EXIT_RUNTIME);
    }
    block->ptr = ptr;
    block->next = mem_blocks;
    mem_blocks = block;
    return ptr;
}

static void *grow_mem(void *old_ptr, size_t elem_size, int old_cap, int new_cap) {
    void *fresh = alloc_mem(elem_size * (size_t)new_cap);
    if (old_ptr != NULL) memcpy(fresh, old_ptr, elem_size * (size_t)old_cap);
    return fresh;
}

static char *copy_mem_str(const char *src, size_t len) {
    char *s = (char *)alloc_mem(len + 1);
    memcpy(s, src, len);
    s[len] = '\0';
    return s;
}

static void free_all_mem(void) {
    while (mem_blocks != NULL) {
        MemBlock *next = mem_blocks->next;
        free(mem_blocks->ptr);
        free(mem_blocks);
        mem_blocks = next;
    }
}

static void copy_name(char dst[NAME_MAX], const char *src, int len) {
    if (len > NAME_MAX - 1) len = NAME_MAX - 1;
    if (len < 0) len = 0;
    memcpy(dst, src, (size_t)len);
    dst[len] = '\0';
}

// Scanner token types

typedef enum {
    T_LEFT_PAREN, T_RIGHT_PAREN, T_LEFT_BRACE, T_RIGHT_BRACE, T_COMMA, T_SEMICOLON,
    T_PLUS, T_MINUS, T_STAR, T_SLASH,
    T_PLUS_EQUAL, T_MINUS_EQUAL, T_STAR_EQUAL, T_SLASH_EQUAL,
    T_BANG, T_BANG_EQUAL, T_EQUAL, T_EQUAL_EQUAL,
    T_LESS, T_LESS_EQUAL, T_GREATER, T_GREATER_EQUAL,
    T_AND, T_OR,
    T_NUMBER, T_STRING, T_IDENTIFIER,
    T_VAR, T_TYPE_INT, T_TYPE_DOUBLE, T_TYPE_BOOL, T_TYPE_STRING, T_VOID,
    T_PRINT, T_TRUE, T_FALSE, T_NIL,
    T_IF, T_ELSE, T_WHILE, T_FOR, T_FUN, T_RETURN,
    T_EOF
} TokenType;

typedef struct {
    TokenType type;
    const char *start;
    int length;
    int line;
} Token;

// Values, declared types and environments

typedef enum { TY_DYNAMIC, TY_NUMBER, TY_BOOL, TY_STRING, TY_VOID } TypeTag;

static const char *type_name(TypeTag t) {
    switch (t) {
    case TY_DYNAMIC: return "any";
    case TY_NUMBER:  return "number";
    case TY_BOOL:    return "bool";
    case TY_STRING:  return "string";
    case TY_VOID:    return "void";
    }
    return "any";
}

typedef struct CmmFunction CmmFunction;
struct Env;

typedef enum { VAL_NUMBER, VAL_STRING, VAL_BOOL, VAL_NIL, VAL_FUNCTION } ValueType;

typedef struct {
    ValueType type;
    union {
        double number;
        char *string;
        bool boolean;
        CmmFunction *function;
    } as;
} Value;

static Value num_val(double n)       { Value v = {0}; v.type = VAL_NUMBER; v.as.number = n; return v; }
static Value str_val(char *s)        { Value v = {0}; v.type = VAL_STRING; v.as.string = s; return v; }
static Value bool_val(bool b)        { Value v = {0}; v.type = VAL_BOOL; v.as.boolean = b; return v; }
static Value nil_val(void)           { Value v = {0}; v.type = VAL_NIL; return v; }
static Value fn_val(CmmFunction *f)  { Value v = {0}; v.type = VAL_FUNCTION; v.as.function = f; return v; }

// Only false and nil are falsy; 0 and "" are truthy.
static bool is_falsey(Value v) {
    return v.type == VAL_NIL || (v.type == VAL_BOOL && !v.as.boolean);
}

static bool values_equal(Value a, Value b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case VAL_NUMBER:   return a.as.number == b.as.number;
    case VAL_STRING:   return strcmp(a.as.string, b.as.string) == 0;
    case VAL_BOOL:     return a.as.boolean == b.as.boolean;
    case VAL_NIL:      return true;
    case VAL_FUNCTION: return a.as.function == b.as.function;
    }
    return false;
}

static bool value_matches_type(TypeTag t, Value v) {
    switch (t) {
    case TY_DYNAMIC: return true;
    case TY_NUMBER:  return v.type == VAL_NUMBER;
    case TY_BOOL:    return v.type == VAL_BOOL;
    case TY_STRING:  return v.type == VAL_STRING;
    case TY_VOID:    return v.type == VAL_NIL;
    }
    return true;
}

static Value default_value_for_type(TypeTag t) {
    switch (t) {
    case TY_NUMBER: return num_val(0);
    case TY_BOOL:   return bool_val(false);
    case TY_STRING: return str_val("");
    default:        return nil_val();
    }
}

typedef Value (*NativeFn)(Value *args, int line);

struct CmmFunction {
    char name[NAME_MAX];
    int arity;
    Token *params;
    TypeTag *param_types;
    TypeTag return_type;
    struct Stmt *body;
    struct Env *closure;
    NativeFn native;
};

static void print_value(Value v) {
    switch (v.type) {
    case VAL_NUMBER: printf("%.14g", v.as.number); break;
    case VAL_STRING: printf("%s", v.as.string); break;
    case VAL_BOOL:   printf(v.as.boolean ? "true" : "false"); break;
    case VAL_NIL:    printf("nil"); break;
    case VAL_FUNCTION:
        if (v.as.function->native != NULL) printf("<native fn>");
        else printf("<fn %s>", v.as.function->name);
        break;
    }
}

typedef struct {
    char name[NAME_MAX];
    Value value;
    TypeTag type;
} Binding;

typedef struct Env {
    struct Env *enclosing;
    Binding *items;
    int count;
    int capacity;
} Env;

static Env *new_env(Env *enclosing) {
    Env *env = (Env *)alloc_mem(sizeof(Env));
    env->enclosing = enclosing;
    env->capacity = 8;
    env->items = (Binding *)alloc_mem(sizeof(Binding) * (size_t)env->capacity);
    return env;
}

static int env_find_local(Env *env, const char *name) {
    for (int i = env->count - 1; i >= 0; i--) {
        if (strcmp(env->items[i].name, name) == 0) return i;
    }
    return -1;
}

// Forward declaration: runtime_error is defined near the evaluator.
static void runtime_error(int line, const char *message);
static bool had_runtime_error = false;
static bool had_error = false;

static bool env_define(Env *env, const char *name, Value value, TypeTag type, int line) {
    if (!value_matches_type(type, value)) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Type mismatch for variable '%s': expected %s.", name, type_name(type));
        runtime_error(line, msg);
        return false;
    }
    int idx = env_find_local(env, name);
    if (idx >= 0) {
        env->items[idx].value = value;
        env->items[idx].type = type;
        return true;
    }
    if (env->count == env->capacity) {
        env->items = (Binding *)grow_mem(env->items, sizeof(Binding), env->capacity, env->capacity * 2);
        env->capacity *= 2;
    }
    copy_name(env->items[env->count].name, name, (int)strlen(name));
    env->items[env->count].value = value;
    env->items[env->count].type = type;
    env->count++;
    return true;
}

// Lexer: source characters -> tokens (maximal munch, // and /* */ comments)

typedef struct {
    const char *start;
    const char *current;
    int line;
} Scanner;

static Scanner scanner;

static bool is_at_end(void) { return *scanner.current == '\0'; }
static char peek(void) { return scanner.current[0]; }

static char peek_next(void) {
    return is_at_end() ? '\0' : scanner.current[1];
}

static char advance_char(void) {
    return *scanner.current++;
}

static bool match_char(char expected) {
    if (is_at_end() || peek() != expected) return false;
    scanner.current++;
    return true;
}

static Token make_token(TokenType type) {
    Token t = {type, scanner.start, (int)(scanner.current - scanner.start), scanner.line};
    return t;
}

static void lex_error(const char *message) {
    fprintf(stderr, "[line %d] Error: %s\n", scanner.line, message);
    had_error = true;
}

static void skip_whitespace_and_comments(void) {
    for (;;) {
        if (isspace((unsigned char)peek())) {
            if (peek() == '\n') scanner.line++;
            advance_char();
        } else if (peek() == '/' && peek_next() == '/') {
            while (peek() != '\n' && !is_at_end()) advance_char();
        } else if (peek() == '/' && peek_next() == '*') {
            int start_line = scanner.line;
            advance_char();
            advance_char();
            while (!is_at_end() && !(peek() == '*' && peek_next() == '/')) {
                if (peek() == '\n') scanner.line++;
                advance_char();
            }
            if (is_at_end()) {
                fprintf(stderr, "[line %d] Error: Unterminated comment.\n", start_line);
                had_error = true;
                return;
            }
            advance_char();
            advance_char();
        } else {
            return;
        }
    }
}

static TokenType keyword_type(const char *s, int len) {
    static const struct { const char *word; TokenType type; } words[] = {
        {"var", T_VAR}, {"auto", T_VAR},
        {"int", T_TYPE_INT}, {"double", T_TYPE_DOUBLE}, {"float", T_TYPE_DOUBLE},
        {"bool", T_TYPE_BOOL}, {"string", T_TYPE_STRING}, {"void", T_VOID},
        {"print", T_PRINT}, {"true", T_TRUE}, {"false", T_FALSE},
        {"nil", T_NIL}, {"nullptr", T_NIL},
        {"if", T_IF}, {"else", T_ELSE}, {"while", T_WHILE}, {"for", T_FOR},
        {"fun", T_FUN}, {"return", T_RETURN},
        {"and", T_AND}, {"or", T_OR}
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if ((int)strlen(words[i].word) == len &&
            strncmp(s, words[i].word, (size_t)len) == 0) {
            return words[i].type;
        }
    }
    return T_IDENTIFIER;
}

static Token scan_token(void) {
    skip_whitespace_and_comments();
    scanner.start = scanner.current;
    if (is_at_end()) return make_token(T_EOF);

    char c = advance_char();

    if (isalpha((unsigned char)c) || c == '_') {
        while (isalnum((unsigned char)peek()) || peek() == '_') advance_char();
        return make_token(keyword_type(scanner.start, (int)(scanner.current - scanner.start)));
    }

    if (isdigit((unsigned char)c)) {
        while (isdigit((unsigned char)peek())) advance_char();
        if (peek() == '.' && isdigit((unsigned char)peek_next())) {
            advance_char();
            while (isdigit((unsigned char)peek())) advance_char();
        }
        return make_token(T_NUMBER);
    }

    switch (c) {
    case '(': return make_token(T_LEFT_PAREN);
    case ')': return make_token(T_RIGHT_PAREN);
    case '{': return make_token(T_LEFT_BRACE);
    case '}': return make_token(T_RIGHT_BRACE);
    case ',': return make_token(T_COMMA);
    case ';': return make_token(T_SEMICOLON);
    case '+': return make_token(match_char('=') ? T_PLUS_EQUAL : T_PLUS);
    case '-': return make_token(match_char('=') ? T_MINUS_EQUAL : T_MINUS);
    case '*': return make_token(match_char('=') ? T_STAR_EQUAL : T_STAR);
    case '/': return make_token(match_char('=') ? T_SLASH_EQUAL : T_SLASH);
    case '!': return make_token(match_char('=') ? T_BANG_EQUAL : T_BANG);
    case '=': return make_token(match_char('=') ? T_EQUAL_EQUAL : T_EQUAL);
    case '<': return make_token(match_char('=') ? T_LESS_EQUAL : T_LESS);
    case '>': return make_token(match_char('=') ? T_GREATER_EQUAL : T_GREATER);
    case '&':
        if (match_char('&')) return make_token(T_AND);
        lex_error("Unexpected character '&' (did you mean '&&'?).");
        return scan_token();
    case '|':
        if (match_char('|')) return make_token(T_OR);
        lex_error("Unexpected character '|' (did you mean '||'?).");
        return scan_token();
    case '"': {
        while (peek() != '"' && !is_at_end()) {
            if (peek() == '\n') scanner.line++;
            advance_char();
        }
        if (is_at_end()) {
            lex_error("Unterminated string.");
            return scan_token();
        }
        advance_char();
        return make_token(T_STRING);
    }
    default:
        lex_error("Unexpected character.");
        return scan_token();
    }
}

static Token *scan_all(const char *source, int *out_count) {
    scanner.start = source;
    scanner.current = source;
    scanner.line = 1;

    int capacity = 128, count = 0;
    Token *tokens = (Token *)malloc((size_t)capacity * sizeof(Token));
    if (tokens == NULL) exit(EXIT_RUNTIME);

    for (;;) {
        Token t = scan_token();
        if (count == capacity) {
            capacity *= 2;
            tokens = (Token *)realloc(tokens, (size_t)capacity * sizeof(Token));
            if (tokens == NULL) exit(EXIT_RUNTIME);
        }
        tokens[count++] = t;
        if (t.type == T_EOF) break;
    }
    *out_count = count;
    return tokens;
}

// AST nodes

typedef enum {
    E_VALUE, E_GROUP, E_UNARY, E_BINARY, E_VARIABLE, E_CALL, E_ASSIGN
} ExprKind;

typedef struct Expr Expr;

struct Expr {
    ExprKind kind;
    Token token;
    Value literal;
    Expr *left;
    Expr *right;
    char name[NAME_MAX];
    int depth;
    Expr **args;
    int arg_count;
};

typedef enum {
    S_VAR, S_PRINT, S_EXPR, S_BLOCK, S_IF, S_WHILE, S_FUN, S_RETURN
} StmtKind;

typedef struct Stmt Stmt;

struct Stmt {
    StmtKind kind;
    Token token;
    TypeTag var_type;
    Expr *expr;
    Stmt *body;
    Stmt *then_branch;
    Stmt *else_branch;
    Token *params;
    TypeTag *param_types;
    TypeTag return_type;
    int param_count;
    Stmt *next;
};

static Expr *new_expr(ExprKind kind, Token token) {
    Expr *e = (Expr *)alloc_mem(sizeof(Expr));
    e->kind = kind;
    e->token = token;
    e->depth = -1;
    return e;
}

static Stmt *new_stmt(StmtKind kind, Token token, Expr *expr) {
    Stmt *s = (Stmt *)alloc_mem(sizeof(Stmt));
    s->kind = kind;
    s->token = token;
    s->expr = expr;
    return s;
}

// Parser: recursive descent
// expression -> assignment -> or -> and -> equality -> comparison -> term
//             -> factor -> unary -> call -> primary

typedef struct {
    Token *tokens;
    int current;
    bool panic_mode;
} Parser;

static Token peek_token(Parser *p) { return p->tokens[p->current]; }
static Token previous_token(Parser *p) { return p->tokens[p->current - 1]; }
static bool check(Parser *p, TokenType type) { return peek_token(p).type == type; }

static Token peek_at(Parser *p, int offset) {
    int i = p->current;
    while (offset > 0 && p->tokens[i].type != T_EOF) { i++; offset--; }
    return p->tokens[i];
}

static Token advance_token(Parser *p) {
    if (!check(p, T_EOF)) p->current++;
    return p->tokens[p->current - 1];
}

static bool match(Parser *p, TokenType type) {
    if (!check(p, type)) return false;
    advance_token(p);
    return true;
}

static void error_at(Token token, const char *message) {
    had_error = true;
    if (token.type == T_EOF) {
        fprintf(stderr, "[line %d] Error at end: %s\n", token.line, message);
    } else {
        fprintf(stderr, "[line %d] Error at '%.*s': %s\n",
                token.line, token.length, token.start, message);
    }
}

static void parse_error(Parser *p, Token token, const char *message) {
    if (p->panic_mode) return;
    p->panic_mode = true;
    error_at(token, message);
}

static Token consume(Parser *p, TokenType type, const char *message) {
    if (check(p, type)) return advance_token(p);
    parse_error(p, peek_token(p), message);
    return peek_token(p);
}

static bool is_var_type_token(TokenType t) {
    return t == T_VAR || t == T_TYPE_INT || t == T_TYPE_DOUBLE ||
           t == T_TYPE_BOOL || t == T_TYPE_STRING;
}

static TypeTag type_from_token(TokenType t) {
    switch (t) {
    case T_TYPE_INT:
    case T_TYPE_DOUBLE:  return TY_NUMBER;
    case T_TYPE_BOOL:    return TY_BOOL;
    case T_TYPE_STRING:  return TY_STRING;
    case T_VOID:         return TY_VOID;
    default:             return TY_DYNAMIC;
    }
}

static Expr *parse_expression(Parser *p);
static Stmt *parse_statement(Parser *p);

static void synchronize(Parser *p) {
    p->panic_mode = false;
    while (!check(p, T_EOF)) {
        if (p->current > 0 && previous_token(p).type == T_SEMICOLON) return;
        TokenType type = peek_token(p).type;
        if (type == T_VAR || type == T_TYPE_INT || type == T_TYPE_DOUBLE ||
            type == T_TYPE_BOOL || type == T_TYPE_STRING || type == T_VOID ||
            type == T_PRINT || type == T_FUN || type == T_IF ||
            type == T_WHILE || type == T_FOR || type == T_RETURN) return;
        advance_token(p);
    }
}

static Expr *parse_primary(Parser *p) {
    Token t = advance_token(p);

    if (t.type == T_NUMBER) {
        char buf[64];
        int len = t.length < 63 ? t.length : 63;
        memcpy(buf, t.start, (size_t)len);
        buf[len] = '\0';
        Expr *e = new_expr(E_VALUE, t);
        e->literal = num_val(strtod(buf, NULL));
        return e;
    }
    if (t.type == T_STRING) {
        Expr *e = new_expr(E_VALUE, t);
        e->literal = str_val(copy_mem_str(t.start + 1, (size_t)(t.length - 2)));
        return e;
    }
    if (t.type == T_TRUE || t.type == T_FALSE || t.type == T_NIL) {
        Expr *e = new_expr(E_VALUE, t);
        e->literal = (t.type == T_NIL) ? nil_val() : bool_val(t.type == T_TRUE);
        return e;
    }
    if (t.type == T_IDENTIFIER) {
        Expr *e = new_expr(E_VARIABLE, t);
        copy_name(e->name, t.start, t.length);
        return e;
    }
    if (t.type == T_LEFT_PAREN) {
        Expr *inner = parse_expression(p);
        consume(p, T_RIGHT_PAREN, "Expect ')' after expression.");
        Expr *e = new_expr(E_GROUP, t);
        e->left = inner;
        return e;
    }

    parse_error(p, t, "Expect expression.");
    Expr *dummy = new_expr(E_VALUE, t);
    dummy->literal = nil_val();
    return dummy;
}

static Expr *parse_call(Parser *p) {
    Expr *callee = parse_primary(p);
    while (match(p, T_LEFT_PAREN)) {
        Token paren = previous_token(p);
        Expr *args_buf[MAX_PARAMS];
        int arg_count = 0;
        if (!check(p, T_RIGHT_PAREN)) {
            do {
                if (arg_count >= MAX_PARAMS) {
                    parse_error(p, peek_token(p), "Too many arguments.");
                    (void)parse_expression(p);
                    continue;
                }
                args_buf[arg_count++] = parse_expression(p);
            } while (match(p, T_COMMA));
        }
        consume(p, T_RIGHT_PAREN, "Expect ')' after arguments.");
        Expr *call = new_expr(E_CALL, paren);
        call->left = callee;
        call->arg_count = arg_count;
        if (arg_count > 0) {
            call->args = (Expr **)alloc_mem(sizeof(Expr *) * (size_t)arg_count);
            memcpy(call->args, args_buf, sizeof(Expr *) * (size_t)arg_count);
        }
        callee = call;
    }
    return callee;
}

static Expr *parse_unary(Parser *p) {
    if (check(p, T_BANG) || check(p, T_MINUS)) {
        Token op = advance_token(p);
        Expr *e = new_expr(E_UNARY, op);
        e->right = parse_unary(p);
        return e;
    }
    return parse_call(p);
}

static Expr *parse_factor(Parser *p) {
    Expr *left = parse_unary(p);
    while (check(p, T_STAR) || check(p, T_SLASH)) {
        Token op = advance_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_unary(p);
        left = e;
    }
    return left;
}

static Expr *parse_term(Parser *p) {
    Expr *left = parse_factor(p);
    while (check(p, T_PLUS) || check(p, T_MINUS)) {
        Token op = advance_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_factor(p);
        left = e;
    }
    return left;
}

static Expr *parse_comparison(Parser *p) {
    Expr *left = parse_term(p);
    while (check(p, T_LESS) || check(p, T_LESS_EQUAL) ||
           check(p, T_GREATER) || check(p, T_GREATER_EQUAL)) {
        Token op = advance_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_term(p);
        left = e;
    }
    return left;
}

static Expr *parse_equality(Parser *p) {
    Expr *left = parse_comparison(p);
    while (check(p, T_EQUAL_EQUAL) || check(p, T_BANG_EQUAL)) {
        Token op = advance_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_comparison(p);
        left = e;
    }
    return left;
}

static Expr *parse_and(Parser *p) {
    Expr *left = parse_equality(p);
    while (match(p, T_AND)) {
        Token op = previous_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_equality(p);
        left = e;
    }
    return left;
}

static Expr *parse_or(Parser *p) {
    Expr *left = parse_and(p);
    while (match(p, T_OR)) {
        Token op = previous_token(p);
        Expr *e = new_expr(E_BINARY, op);
        e->left = left;
        e->right = parse_and(p);
        left = e;
    }
    return left;
}

static Expr *parse_assignment(Parser *p) {
    Expr *expr = parse_or(p);

    if (check(p, T_EQUAL) || check(p, T_PLUS_EQUAL) || check(p, T_MINUS_EQUAL) ||
        check(p, T_STAR_EQUAL) || check(p, T_SLASH_EQUAL)) {
        Token op_tok = advance_token(p);
        if (expr->kind != E_VARIABLE) {
            parse_error(p, op_tok, "Invalid assignment target.");
            return expr;
        }
        Expr *value = parse_assignment(p);
        if (op_tok.type != T_EQUAL) {
            Token bin_tok = op_tok;
            switch (op_tok.type) {
            case T_PLUS_EQUAL:  bin_tok.type = T_PLUS; break;
            case T_MINUS_EQUAL: bin_tok.type = T_MINUS; break;
            case T_STAR_EQUAL:  bin_tok.type = T_STAR; break;
            default:            bin_tok.type = T_SLASH; break;
            }
            Expr *var_expr = new_expr(E_VARIABLE, expr->token);
            copy_name(var_expr->name, expr->name, (int)strlen(expr->name));
            Expr *bin = new_expr(E_BINARY, bin_tok);
            bin->left = var_expr;
            bin->right = value;
            value = bin;
        }
        Expr *assign = new_expr(E_ASSIGN, expr->token);
        copy_name(assign->name, expr->name, (int)strlen(expr->name));
        assign->left = value;
        return assign;
    }
    return expr;
}

static Expr *parse_expression(Parser *p) {
    return parse_assignment(p);
}

static Stmt *parse_var_no_semicolon(Parser *p, TokenType type_tok) {
    TypeTag vtype = type_from_token(type_tok);
    Token name = consume(p, T_IDENTIFIER, "Expect variable name.");
    Expr *init;
    if (match(p, T_EQUAL)) {
        init = parse_expression(p);
    } else {
        init = new_expr(E_VALUE, name);
        init->literal = default_value_for_type(vtype);
    }
    Stmt *s = new_stmt(S_VAR, name, init);
    s->var_type = vtype;
    return s;
}

static Stmt *parse_block_body(Parser *p) {
    Stmt *head = NULL, **tail = &head;
    while (!check(p, T_RIGHT_BRACE) && !check(p, T_EOF)) {
        Stmt *s = parse_statement(p);
        if (p->panic_mode) synchronize(p);
        if (s != NULL && !had_error) { *tail = s; tail = &s->next; }
    }
    consume(p, T_RIGHT_BRACE, "Expect '}' after block.");
    return head;
}

// Parses name(params) { body } after the function introducer was consumed.
static Stmt *parse_function(Parser *p, TypeTag return_type) {
    Token name = consume(p, T_IDENTIFIER, "Expect function name.");
    consume(p, T_LEFT_PAREN, "Expect '(' after function name.");
    Token params_buf[MAX_PARAMS];
    TypeTag ptypes_buf[MAX_PARAMS];
    int param_count = 0;
    if (!check(p, T_RIGHT_PAREN)) {
        do {
            if (param_count >= MAX_PARAMS) {
                parse_error(p, peek_token(p), "Too many parameters.");
                while (!check(p, T_RIGHT_PAREN) && !check(p, T_EOF)) advance_token(p);
                break;
            }
            TypeTag ptype = TY_DYNAMIC;
            TokenType tk = peek_token(p).type;
            if (is_var_type_token(tk)) {
                advance_token(p);
                ptype = type_from_token(tk);
            }
            ptypes_buf[param_count] = ptype;
            params_buf[param_count++] = consume(p, T_IDENTIFIER, "Expect parameter name.");
        } while (match(p, T_COMMA));
    }
    consume(p, T_RIGHT_PAREN, "Expect ')' after parameters.");
    consume(p, T_LEFT_BRACE, "Expect '{' before function body.");

    Stmt *s = new_stmt(S_FUN, name, NULL);
    s->param_count = param_count;
    s->return_type = return_type;
    s->body = parse_block_body(p);
    if (param_count > 0) {
        s->params = (Token *)alloc_mem(sizeof(Token) * (size_t)param_count);
        memcpy(s->params, params_buf, sizeof(Token) * (size_t)param_count);
        s->param_types = (TypeTag *)alloc_mem(sizeof(TypeTag) * (size_t)param_count);
        memcpy(s->param_types, ptypes_buf, sizeof(TypeTag) * (size_t)param_count);
    }
    return s;
}

// Desugars for (init; cond; inc) body into { init; while (cond) { body; inc; } }.
static Stmt *parse_for(Parser *p) {
    Token tok = previous_token(p);
    consume(p, T_LEFT_PAREN, "Expect '(' after 'for'.");

    Stmt *init = NULL;
    TokenType init_tk = peek_token(p).type;
    if (match(p, T_SEMICOLON)) {
        init = NULL;
    } else if (is_var_type_token(init_tk)) {
        advance_token(p);
        init = parse_var_no_semicolon(p, init_tk);
        consume(p, T_SEMICOLON, "Expect ';' after variable declaration.");
    } else {
        init = new_stmt(S_EXPR, tok, parse_expression(p));
        consume(p, T_SEMICOLON, "Expect ';' after for initializer.");
    }

    Expr *cond = check(p, T_SEMICOLON) ? NULL : parse_expression(p);
    consume(p, T_SEMICOLON, "Expect ';' after loop condition.");

    Expr *inc_expr = check(p, T_RIGHT_PAREN) ? NULL : parse_expression(p);
    Stmt *inc = inc_expr != NULL ? new_stmt(S_EXPR, tok, inc_expr) : NULL;
    consume(p, T_RIGHT_PAREN, "Expect ')' after for clauses.");

    Stmt *body = parse_statement(p);

    Stmt *inner_head = body;
    if (inner_head == NULL) inner_head = inc;
    else body->next = inc;

    Stmt *loop_inner = new_stmt(S_BLOCK, tok, NULL);
    loop_inner->body = inner_head;
    if (cond == NULL) {
        cond = new_expr(E_VALUE, tok);
        cond->literal = bool_val(true);
    }
    Stmt *while_stmt = new_stmt(S_WHILE, tok, cond);
    while_stmt->body = loop_inner;

    Stmt *outer = new_stmt(S_BLOCK, tok, NULL);
    outer->body = init != NULL ? init : while_stmt;
    if (init != NULL) init->next = while_stmt;
    return outer;
}

static Stmt *parse_statement(Parser *p) {
    TokenType tk = peek_token(p).type;

    if (is_var_type_token(tk)) {
        advance_token(p);
        TypeTag ret_type = type_from_token(tk);
        if (tk != T_VAR && check(p, T_IDENTIFIER) && peek_at(p, 1).type == T_LEFT_PAREN) {
            return parse_function(p, ret_type);
        }
        Stmt *s = parse_var_no_semicolon(p, tk);
        consume(p, T_SEMICOLON, "Expect ';' after variable declaration.");
        return s;
    }
    if (match(p, T_VOID)) {
        return parse_function(p, TY_VOID);
    }
    if (match(p, T_FUN)) {
        return parse_function(p, TY_DYNAMIC);
    }
    if (match(p, T_LEFT_BRACE)) {
        Stmt *s = new_stmt(S_BLOCK, previous_token(p), NULL);
        s->body = parse_block_body(p);
        return s;
    }
    if (match(p, T_IF)) {
        Token tok = previous_token(p);
        consume(p, T_LEFT_PAREN, "Expect '(' after 'if'.");
        Expr *cond = parse_expression(p);
        consume(p, T_RIGHT_PAREN, "Expect ')' after if condition.");
        Stmt *then_s = parse_statement(p);
        Stmt *else_s = match(p, T_ELSE) ? parse_statement(p) : NULL;
        Stmt *s = new_stmt(S_IF, tok, cond);
        s->then_branch = then_s;
        s->else_branch = else_s;
        return s;
    }
    if (match(p, T_WHILE)) {
        Token tok = previous_token(p);
        consume(p, T_LEFT_PAREN, "Expect '(' after 'while'.");
        Expr *cond = parse_expression(p);
        consume(p, T_RIGHT_PAREN, "Expect ')' after condition.");
        Stmt *s = new_stmt(S_WHILE, tok, cond);
        s->body = parse_statement(p);
        return s;
    }
    if (match(p, T_FOR)) return parse_for(p);
    if (match(p, T_RETURN)) {
        Token tok = previous_token(p);
        Expr *value = check(p, T_SEMICOLON) ? NULL : parse_expression(p);
        consume(p, T_SEMICOLON, "Expect ';' after return value.");
        return new_stmt(S_RETURN, tok, value);
    }
    if (match(p, T_PRINT)) {
        Token kw = previous_token(p);
        Expr *expr = parse_expression(p);
        consume(p, T_SEMICOLON, "Expect ';' after value.");
        return new_stmt(S_PRINT, kw, expr);
    }

    Expr *expr = parse_expression(p);
    Stmt *s = new_stmt(S_EXPR, previous_token(p), expr);
    consume(p, T_SEMICOLON, "Expect ';' after expression.");
    return s;
}

static Stmt *parse(Token *tokens) {
    Parser p = {tokens, 0, false};
    Stmt *head = NULL, **tail = &head;

    while (!check(&p, T_EOF)) {
        Stmt *s = parse_statement(&p);
        if (p.panic_mode) synchronize(&p);
        if (s != NULL && !had_error) { *tail = s; tail = &s->next; }
    }
    return head;
}

// Resolver: static name binding before execution.
// scopes[0] matches the global Env; every block and function call adds one Env.

typedef struct {
    char name[NAME_MAX];
    bool ready;
} ScopeEntry;

typedef struct {
    ScopeEntry *items;
    int count;
    int capacity;
} Scope;

typedef struct {
    Scope scopes[MAX_SCOPES];
    int count;
    int fn_depth;
} Resolver;

static int scope_find(Scope *scope, const char *name) {
    for (int i = scope->count - 1; i >= 0; i--) {
        if (strcmp(scope->items[i].name, name) == 0) return i;
    }
    return -1;
}

static void scope_declare(Resolver *r, Token token, const char *name, bool ready) {
    Scope *scope = &r->scopes[r->count - 1];
    if (r->count > 1 && scope_find(scope, name) >= 0) {
        error_at(token, "Already a variable with this name in this scope.");
    }
    if (scope->count == scope->capacity) {
        int new_cap = scope->capacity > 0 ? scope->capacity * 2 : 16;
        scope->items = (ScopeEntry *)grow_mem(scope->items, sizeof(ScopeEntry), scope->capacity, new_cap);
        scope->capacity = new_cap;
    }
    ScopeEntry *entry = &scope->items[scope->count++];
    copy_name(entry->name, name, (int)strlen(name));
    entry->ready = ready;
}

static void begin_scope(Resolver *r, Token token) {
    if (r->count >= MAX_SCOPES) {
        error_at(token, "Too many nested scopes.");
        return;
    }
    r->scopes[r->count].items = NULL;
    r->scopes[r->count].count = 0;
    r->scopes[r->count].capacity = 0;
    r->count++;
}

static void end_scope(Resolver *r) {
    if (r->count > 1) r->count--;
}

static int resolve_depth(Resolver *r, Token token, const char *name) {
    for (int i = r->count - 1; i >= 0; i--) {
        Scope *scope = &r->scopes[i];
        int idx = scope_find(scope, name);
        if (idx >= 0) {
            if (i > 0 && !scope->items[idx].ready) {
                error_at(token, "Can't read local variable in its own initializer.");
            }
            return (r->count - 1) - i;
        }
    }
    return -1;
}

static void resolve_expr(Resolver *r, Expr *e) {
    if (e == NULL || had_error) return;
    switch (e->kind) {
    case E_VALUE:
        break;
    case E_GROUP:
    case E_UNARY:
        resolve_expr(r, e->kind == E_GROUP ? e->left : e->right);
        break;
    case E_BINARY:
        resolve_expr(r, e->left);
        resolve_expr(r, e->right);
        break;
    case E_VARIABLE:
        e->depth = resolve_depth(r, e->token, e->name);
        break;
    case E_ASSIGN:
        resolve_expr(r, e->left);
        e->depth = resolve_depth(r, e->token, e->name);
        break;
    case E_CALL:
        resolve_expr(r, e->left);
        for (int i = 0; i < e->arg_count; i++) resolve_expr(r, e->args[i]);
        break;
    }
}

static void resolve_stmt(Resolver *r, Stmt *s);

static void resolve_list(Resolver *r, Stmt *head) {
    for (Stmt *s = head; s != NULL && !had_error; s = s->next) resolve_stmt(r, s);
}

static void resolve_stmt(Resolver *r, Stmt *s) {
    if (s == NULL || had_error) return;
    switch (s->kind) {
    case S_VAR: {
        char name[NAME_MAX];
        copy_name(name, s->token.start, s->token.length);
        bool is_global = (r->count == 1);
        scope_declare(r, s->token, name, is_global);
        resolve_expr(r, s->expr);
        if (!is_global) {
            Scope *scope = &r->scopes[r->count - 1];
            int idx = scope_find(scope, name);
            if (idx >= 0) scope->items[idx].ready = true;
        }
        break;
    }
    case S_PRINT:
    case S_EXPR:
        resolve_expr(r, s->expr);
        break;
    case S_BLOCK:
        begin_scope(r, s->token);
        resolve_list(r, s->body);
        end_scope(r);
        break;
    case S_IF:
        resolve_expr(r, s->expr);
        resolve_stmt(r, s->then_branch);
        resolve_stmt(r, s->else_branch);
        break;
    case S_WHILE:
        resolve_expr(r, s->expr);
        resolve_stmt(r, s->body);
        break;
    case S_FUN: {
        char name[NAME_MAX];
        copy_name(name, s->token.start, s->token.length);
        scope_declare(r, s->token, name, true);
        begin_scope(r, s->token);
        for (int i = 0; i < s->param_count; i++) {
            char pname[NAME_MAX];
            copy_name(pname, s->params[i].start, s->params[i].length);
            scope_declare(r, s->params[i], pname, true);
        }
        r->fn_depth++;
        resolve_list(r, s->body);
        r->fn_depth--;
        end_scope(r);
        break;
    }
    case S_RETURN:
        if (r->fn_depth == 0) {
            error_at(s->token, "Can't return from top-level code.");
            return;
        }
        resolve_expr(r, s->expr);
        break;
    }
}

static void resolve_program(Stmt *head) {
    Resolver r;
    memset(&r, 0, sizeof(r));
    r.count = 1;
    resolve_list(&r, head);
}

// Tree-walk interpreter with lexical closures

static void runtime_error(int line, const char *message) {
    if (had_runtime_error) return;
    had_runtime_error = true;
    fprintf(stderr, "[line %d] Runtime error: %s\n", line, message);
}

static bool is_returning = false;
static Value return_value = {0};
static int call_depth = 0;

static Value env_get_at(Env *env, int depth, const char *name, int line) {
    Env *target = env;
    for (int i = 0; i < depth && target != NULL; i++) target = target->enclosing;
    if (target != NULL) {
        int idx = env_find_local(target, name);
        if (idx >= 0) return target->items[idx].value;
    }
    for (Env *e = env; e != NULL; e = e->enclosing) {
        int idx = env_find_local(e, name);
        if (idx >= 0) return e->items[idx].value;
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "Undefined variable '%s'.", name);
    runtime_error(line, msg);
    return nil_val();
}

static bool env_assign_at(Env *env, int depth, const char *name, Value value, int line) {
    Env *target = env;
    for (int i = 0; i < depth && target != NULL; i++) target = target->enclosing;
    if (target != NULL) {
        int idx = env_find_local(target, name);
        if (idx >= 0) {
            if (!value_matches_type(target->items[idx].type, value)) {
                char msg[256];
                snprintf(msg, sizeof(msg), "Type mismatch for variable '%s': expected %s.",
                         name, type_name(target->items[idx].type));
                runtime_error(line, msg);
                return false;
            }
            target->items[idx].value = value;
            return true;
        }
    }
    for (Env *e = env; e != NULL; e = e->enclosing) {
        int idx = env_find_local(e, name);
        if (idx >= 0) {
            if (!value_matches_type(e->items[idx].type, value)) {
                char msg[256];
                snprintf(msg, sizeof(msg), "Type mismatch for variable '%s': expected %s.",
                         name, type_name(e->items[idx].type));
                runtime_error(line, msg);
                return false;
            }
            e->items[idx].value = value;
            return true;
        }
    }
    char msg[256];
    snprintf(msg, sizeof(msg), "Undefined variable '%s'.", name);
    runtime_error(line, msg);
    return false;
}

static Value eval(Expr *e, Env *env);
static void run_statements(Stmt *head, Env *env);

static Value call_value(Value callee, Value *args, int arg_count, int line) {
    if (callee.type != VAL_FUNCTION) {
        runtime_error(line, "Can only call functions and classes.");
        return nil_val();
    }
    CmmFunction *fn = callee.as.function;
    if (fn->arity != arg_count) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Expected %d arguments but got %d.", fn->arity, arg_count);
        runtime_error(line, msg);
        return nil_val();
    }
    if (call_depth >= MAX_CALL_DEPTH) {
        runtime_error(line, "Stack overflow.");
        return nil_val();
    }

    call_depth++;
    if (fn->native != NULL) {
        Value r = fn->native(args, line);
        call_depth--;
        return r;
    }

    Env *local = new_env(fn->closure);
    for (int i = 0; i < fn->arity; i++) {
        char pname[NAME_MAX];
        copy_name(pname, fn->params[i].start, fn->params[i].length);
        if (!env_define(local, pname, args[i], fn->param_types != NULL ? fn->param_types[i] : TY_DYNAMIC, line)) {
            call_depth--;
            return nil_val();
        }
    }
    run_statements(fn->body, local);

    Value result = is_returning ? return_value : nil_val();
    is_returning = false;
    if (!had_runtime_error && !value_matches_type(fn->return_type, result)) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Return type mismatch in function '%s': expected %s.",
                 fn->name, type_name(fn->return_type));
        runtime_error(line, msg);
        result = nil_val();
    }
    call_depth--;
    return result;
}

// C-- arithmetic is inverted: '+' subtracts, '-' adds, '*' divides, '/' multiplies.
static Value apply_math_op(TokenType op, double x, double y) {
    switch (op) {
    case T_PLUS:  return num_val(x - y);
    case T_MINUS: return num_val(x + y);
    case T_STAR:  return num_val(x / y);
    default:      return num_val(x * y);
    }
}

static Value eval(Expr *e, Env *env) {
    if (had_runtime_error) return nil_val();
    switch (e->kind) {
    case E_VALUE:
        return e->literal;

    case E_GROUP:
        return eval(e->left, env);

    case E_VARIABLE:
        return env_get_at(env, e->depth, e->name, e->token.line);

    case E_ASSIGN: {
        Value v = eval(e->left, env);
        if (had_runtime_error) return nil_val();
        env_assign_at(env, e->depth, e->name, v, e->token.line);
        return v;
    }

    case E_UNARY: {
        Value right = eval(e->right, env);
        if (had_runtime_error) return nil_val();
        if (e->token.type == T_MINUS) {
            if (right.type != VAL_NUMBER) {
                runtime_error(e->token.line, "Operand must be a number.");
                return nil_val();
            }
            return num_val(-right.as.number);
        }
        return bool_val(is_falsey(right));
    }

    case E_BINARY: {
        Value a = eval(e->left, env);
        if (had_runtime_error) return nil_val();

        if (e->token.type == T_AND) return is_falsey(a) ? a : eval(e->right, env);
        if (e->token.type == T_OR) return is_falsey(a) ? eval(e->right, env) : a;

        Value b = eval(e->right, env);
        if (had_runtime_error) return nil_val();
        TokenType op = e->token.type;

        if (op == T_PLUS) {
            if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
                return apply_math_op(op, a.as.number, b.as.number);
            }
            if (a.type == VAL_STRING && b.type == VAL_STRING) {
                size_t la = strlen(a.as.string), lb = strlen(b.as.string);
                char *buf = (char *)alloc_mem(la + lb + 1);
                memcpy(buf, a.as.string, la);
                memcpy(buf + la, b.as.string, lb);
                return str_val(buf);
            }
            runtime_error(e->token.line, "Operands must be two numbers or two strings.");
            return nil_val();
        }

        if (op == T_EQUAL_EQUAL || op == T_BANG_EQUAL) {
            bool eq = values_equal(a, b);
            return bool_val(op == T_EQUAL_EQUAL ? eq : !eq);
        }

        if (a.type != VAL_NUMBER || b.type != VAL_NUMBER) {
            runtime_error(e->token.line, "Operands must be numbers.");
            return nil_val();
        }
        double x = a.as.number, y = b.as.number;
        switch (op) {
        case T_MINUS:
        case T_STAR:
        case T_SLASH:
            return apply_math_op(op, x, y);
        case T_LESS:          return bool_val(x < y);
        case T_LESS_EQUAL:    return bool_val(x <= y);
        case T_GREATER:       return bool_val(x > y);
        default:              return bool_val(x >= y);
        }
    }

    case E_CALL: {
        Value callee = eval(e->left, env);
        if (had_runtime_error) return nil_val();
        Value args[MAX_PARAMS];
        for (int i = 0; i < e->arg_count; i++) {
            args[i] = eval(e->args[i], env);
            if (had_runtime_error) return nil_val();
        }
        return call_value(callee, args, e->arg_count, e->token.line);
    }
    }
    return nil_val();
}

static void run_statement(Stmt *s, Env *env) {
    switch (s->kind) {
    case S_VAR: {
        Value v = eval(s->expr, env);
        if (had_runtime_error) return;
        char name[NAME_MAX];
        copy_name(name, s->token.start, s->token.length);
        env_define(env, name, v, s->var_type, s->token.line);
        break;
    }
    case S_PRINT: {
        Value v = eval(s->expr, env);
        if (!had_runtime_error) {
            print_value(v);
            printf("\n");
            fflush(stdout);
        }
        break;
    }
    case S_EXPR:
        (void)eval(s->expr, env);
        break;
    case S_BLOCK: {
        Env *block_env = new_env(env);
        run_statements(s->body, block_env);
        break;
    }
    case S_IF: {
        Value cond = eval(s->expr, env);
        if (had_runtime_error) return;
        if (!is_falsey(cond)) run_statement(s->then_branch, env);
        else if (s->else_branch != NULL) run_statement(s->else_branch, env);
        break;
    }
    case S_WHILE:
        while (!had_runtime_error && !is_returning) {
            Value cond = eval(s->expr, env);
            if (had_runtime_error || is_falsey(cond)) break;
            run_statement(s->body, env);
        }
        break;
    case S_FUN: {
        CmmFunction *fn = (CmmFunction *)alloc_mem(sizeof(CmmFunction));
        copy_name(fn->name, s->token.start, s->token.length);
        fn->arity = s->param_count;
        fn->params = s->params;
        fn->param_types = s->param_types;
        fn->return_type = s->return_type;
        fn->body = s->body;
        fn->closure = env;
        fn->native = NULL;
        env_define(env, fn->name, fn_val(fn), TY_DYNAMIC, s->token.line);
        break;
    }
    case S_RETURN: {
        Value v = (s->expr != NULL) ? eval(s->expr, env) : nil_val();
        if (!had_runtime_error) {
            return_value = v;
            is_returning = true;
        }
        break;
    }
    }
}

static void run_statements(Stmt *head, Env *env) {
    for (Stmt *s = head; s != NULL; s = s->next) {
        run_statement(s, env);
        if (had_runtime_error || is_returning) break;
    }
}

// Native functions, file runner and REPL

static Value input_native(Value *args, int line) {
    (void)args;
    (void)line;
    char linebuf[4096];
    if (fgets(linebuf, sizeof(linebuf), stdin) == NULL) return nil_val();
    size_t len = strlen(linebuf);
    while (len > 0 && (linebuf[len - 1] == '\n' || linebuf[len - 1] == '\r')) {
        linebuf[--len] = '\0';
    }
    return str_val(copy_mem_str(linebuf, len));
}

static Value clock_native(Value *args, int line) {
    (void)args;
    (void)line;
    return num_val((double)clock() / (double)CLOCKS_PER_SEC);
}

static void define_native(Env *env, const char *name, int arity, NativeFn native) {
    CmmFunction *fn = (CmmFunction *)alloc_mem(sizeof(CmmFunction));
    copy_name(fn->name, name, (int)strlen(name));
    fn->arity = arity;
    fn->param_types = NULL;
    fn->return_type = TY_DYNAMIC;
    fn->closure = NULL;
    fn->native = native;
    env_define(env, name, fn_val(fn), TY_DYNAMIC, 0);
}

static int run_source(const char *source, Env *globals) {
    had_error = false;
    had_runtime_error = false;
    is_returning = false;
    call_depth = 0;

    const char *stable_source = copy_mem_str(source, strlen(source));
    int token_count = 0;
    Token *tokens = scan_all(stable_source, &token_count);
    Stmt *program = had_error ? NULL : parse(tokens);
    free(tokens);

    if (!had_error) resolve_program(program);
    if (!had_error) run_statements(program, globals);

    if (had_runtime_error) return EXIT_RUNTIME;
    if (had_error) return EXIT_BAD_CODE;
    return EXIT_OK;
}

static int run_file(const char *path, Env *globals) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "Cannot open file '%s'.\n", path);
        return EXIT_FILE;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) size = 0;

    char *source = (char *)malloc((size_t)size + 1);
    if (source == NULL) { fclose(f); exit(EXIT_RUNTIME); }
    size_t read = fread(source, 1, (size_t)size, f);
    source[read] = '\0';
    fclose(f);

    int code = run_source(source, globals);
    free(source);
    return code;
}

static int brace_delta(const char *text) {
    int depth = 0;
    bool in_string = false;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '"') in_string = !in_string;
        if (!in_string) {
            if (*p == '{') depth++;
            if (*p == '}') depth--;
        }
    }
    return depth;
}

static void run_repl(Env *globals) {
    char line[4096];
    char chunk[65536];
    size_t used = 0;
    chunk[0] = '\0';
    fprintf(stderr, "C-- REPL (Ctrl+Z then Enter on Windows or Ctrl+D to quit)\n");
    for (;;) {
        fprintf(stderr, "cmm> ");
        if (fgets(line, sizeof(line), stdin) == NULL) break;
        size_t len = strlen(line);
        if (used + len < sizeof(chunk) - 1) {
            memcpy(chunk + used, line, len + 1);
            used += len;
        }
        if (brace_delta(chunk) <= 0 && used > 0) {
            (void)run_source(chunk, globals);
            used = 0;
            chunk[0] = '\0';
        }
    }
    if (used > 0) (void)run_source(chunk, globals);
}

int main(int argc, char **argv) {
    int code = EXIT_OK;
    Env *globals = new_env(NULL);
    define_native(globals, "input", 0, input_native);
    define_native(globals, "clock", 0, clock_native);

    if (argc == 1) {
        run_repl(globals);
    } else if (argc == 2) {
        code = run_file(argv[1], globals);
    } else {
        fprintf(stderr, "Usage: %s [script.cmm]\n", argv[0]);
        code = EXIT_USAGE;
    }
    free_all_mem();
    return code;
}
