// External scanner for tree-sitter-nats-server-conf.
//
// nats-server's config lexer (conf/lex.go) is a state machine: the same
// character means different things in key position, value position and array
// position.  This scanner mirrors it.  The parser tells us which position we
// are in through valid_symbols:
//
//   key position    IDENTIFIER is valid           (lexKeyStart, lexMapKeyStart)
//   value position  BARE_STRING is valid, IDENTIFIER is not        (lexValue)
//   COMMENT is valid between statements and between array values, but not
//   straight after a key, which is why `password: #secret` is a string, as
//   it is upstream.
//
// Where this scanner is deliberately more lenient than upstream, it says so.
// Before changing anything, read .claude/skills/sync-with-nats-server/SKILL.md.

#include "tree_sitter/parser.h"
#include <stdbool.h>
#include <stdint.h>

enum TokenType {
  BARE_STRING,
  COMMENT,
  IDENTIFIER,
  BOOLEAN,
  NUMBER,
  DATETIME,
  VARIABLE_REFERENCE,
  BLOCK_STRING,
  KEY_SEP_EQUAL,
  KEY_SEP_COLON,
  DURATION,
};

#define WORD_BUF 8
#define TOKEN_BUF 48

// The characters of the token being scanned, for checks that need all of it.
typedef struct {
  int32_t c[TOKEN_BUF];
  int len;
} Token;

// Consume the lookahead character, recording it in tok when given.
static void take(TSLexer *lexer, Token *tok) {
  if (tok) {
    if (tok->len < TOKEN_BUF) tok->c[tok->len] = lexer->lookahead;
    tok->len++;
  }
  lexer->advance(lexer, false);
}

static bool is_space(int32_t c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_digit(int32_t c) { return c >= '0' && c <= '9'; }

static int32_t lower(int32_t c) {
  return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

// lexString: an unquoted value ends at whitespace, newline, ';', ',', ']',
// '}' or a single quote.  Everything else, including # { ( $ = : and
// non-ASCII, is part of the value.
static bool ends_unquoted(int32_t c) {
  return is_space(c) || c == ';' || c == ',' || c == ']' || c == '}' ||
         c == '\'';
}

// lexNumberOrDateOrStringOrIP / lexConvenientNumber: an integer ends at
// whitespace, newline, '}', ';' or ','.  Upstream does NOT end it at ']', so
// `[1, 2]` is a lexer error in nats-server; we accept it (lenient).
static bool ends_number(int32_t c) {
  return is_space(c) || c == ';' || c == ',' || c == '}' || c == ']';
}

// lexKey: upstream takes everything up to whitespace, '=' or ':'.  We also
// stop at structural characters so that `cluster{` and `a,b` are not keys
// (deviation: upstream rejects the first and accepts the second as a key).
static bool ends_key(int32_t c) {
  return is_space(c) || c == '=' || c == ':' || c == '{' || c == '}' ||
         c == '[' || c == ']' || c == ',' || c == ';';
}

// isNumberSuffix: k m g t p e (any case), optionally followed by b/B/i/I.
static bool is_size_suffix(int32_t c) {
  c = lower(c);
  return c == 'k' || c == 'm' || c == 'g' || c == 't' || c == 'p' || c == 'e';
}

static bool is_size_suffix_tail(int32_t c) {
  c = lower(c);
  return c == 'b' || c == 'i';
}

// Case-insensitive comparison of a recorded prefix with a lower-case word.
static bool word_is(const int32_t *buf, int len, const char *word) {
  int i = 0;
  for (; word[i]; i++) {
    if (i >= len || lower(buf[i]) != word[i]) return false;
  }
  return i == len;
}

// isBool: the whole unquoted value, case-insensitively.
static bool is_boolean_word(const int32_t *buf, int len) {
  return word_is(buf, len, "true") || word_is(buf, len, "false") ||
         word_is(buf, len, "yes") || word_is(buf, len, "no") ||
         word_is(buf, len, "on") || word_is(buf, len, "off");
}

static void consume_line(TSLexer *lexer) {
  while (!lexer->eof(lexer) && lexer->lookahead != '\n' &&
         lexer->lookahead != '\r') {
    lexer->advance(lexer, false);
  }
}

// Consume the rest of an unquoted value.  A backslash escapes the next
// character (lexStringEscape), so `a\ b` stays one token.  Records the first
// WORD_BUF characters in buf and the total length in *len.
static void consume_unquoted(TSLexer *lexer, int32_t *buf, int *len) {
  while (!lexer->eof(lexer) && !ends_unquoted(lexer->lookahead)) {
    int32_t c = lexer->lookahead;
    if (buf && *len < WORD_BUF) buf[*len] = c;
    (*len)++;
    lexer->advance(lexer, false);
    if (c == '\\' && !lexer->eof(lexer) && lexer->lookahead != '\n') {
      (*len)++;
      lexer->advance(lexer, false);
    }
  }
}

// Emit `sym` if the parser wants it here, else fall back to a bare string
// (e.g. `include 1.conf`, where only a string is valid).
static bool finish(TSLexer *lexer, const bool *valid, enum TokenType sym) {
  lexer->mark_end(lexer);
  if (valid[sym]) {
    lexer->result_symbol = sym;
    return true;
  }
  if (valid[BARE_STRING]) {
    lexer->result_symbol = BARE_STRING;
    return true;
  }
  return false;
}

// Go's time.ParseDuration syntax, which nats-server option handlers use for
// unquoted duration strings: one or more <number><unit>, number being
// digits with an optional fraction, unit one of ns us µs μs ms s m h.
static bool is_duration(const Token *tok) {
  if (tok->len == 0 || tok->len > TOKEN_BUF) return false;
  const int32_t *c = tok->c;
  int n = tok->len, i = 0;
  if (c[0] == '-' || c[0] == '+') i++;
  if (i == n) return false;
  while (i < n) {
    int digits = 0;
    while (i < n && is_digit(c[i])) { i++; digits++; }
    if (i < n && c[i] == '.') {
      i++;
      while (i < n && is_digit(c[i])) { i++; digits++; }
    }
    if (digits == 0 || i == n) return false;
    if (i + 1 < n && c[i + 1] == 's' &&
        (c[i] == 'n' || c[i] == 'u' || c[i] == 0xB5 || c[i] == 0x3BC ||
         c[i] == 'm')) {
      i += 2;
    } else if (c[i] == 's' || c[i] == 'm' || c[i] == 'h') {
      i += 1;
    } else {
      return false;
    }
  }
  return true;
}

// Whatever has been consumed so far turned out not to be a number or
// datetime: upstream switches to lexString and so do we.  The lexer calls it
// a string; if it has the shape of a Go duration (30s, 1h30m, 100ms) we
// emit DURATION so editors can tell it apart, unless only strings are valid.
static bool finish_as_string(TSLexer *lexer, const bool *valid, Token *tok) {
  while (!lexer->eof(lexer) && !ends_unquoted(lexer->lookahead)) {
    int32_t c = lexer->lookahead;
    take(lexer, tok);
    if (c == '\\' && !lexer->eof(lexer) && lexer->lookahead != '\n') {
      take(lexer, tok);
    }
  }
  if (tok && is_duration(tok)) return finish(lexer, valid, DURATION);
  return finish(lexer, valid, BARE_STRING);
}

static bool at_number_end(TSLexer *lexer) {
  return lexer->eof(lexer) || ends_number(lexer->lookahead);
}

// lexNumberOrDateOrStringOrIP, lexNegNumber, lexFloat, lexIPAddr,
// lexConvenientNumber, lexDateAfterYear.
static bool scan_number_or_string(TSLexer *lexer, const bool *valid) {
  Token tok = {.len = 0};
  bool negative = false;
  if (lexer->lookahead == '-') {
    negative = true;
    take(lexer, &tok);
    // Upstream: "Expected a digit".  Lenient: treat as a string.
    if (lexer->eof(lexer) || !is_digit(lexer->lookahead)) {
      return finish_as_string(lexer, valid, &tok);
    }
  }

  int digits = 0;
  while (!lexer->eof(lexer) && is_digit(lexer->lookahead)) {
    digits++;
    take(lexer, &tok);
  }

  int32_t c = lexer->lookahead;

  // YYYY-MM-DDTHH:MM:SSZ (lexDateAfterYear)
  if (!negative && c == '-' && digits == 4) {
    static const char pattern[] = "-00-00T00:00:00Z";
    for (int i = 0; pattern[i]; i++) {
      int32_t ch = lexer->lookahead;
      bool ok = pattern[i] == '0' ? is_digit(ch) : ch == pattern[i];
      if (lexer->eof(lexer) || !ok) return finish_as_string(lexer, valid, &tok);
      take(lexer, &tok);
    }
    if (at_number_end(lexer)) return finish(lexer, valid, DATETIME);
    return finish_as_string(lexer, valid, &tok);
  }

  // Float, or an IP address once a second '.' shows up (lexIPAddr).
  if (c == '.') {
    take(lexer, &tok);
    if (lexer->eof(lexer) || !is_digit(lexer->lookahead)) {
      return finish_as_string(lexer, valid, &tok);
    }
    while (!lexer->eof(lexer) && is_digit(lexer->lookahead)) {
      take(lexer, &tok);
    }
    if (at_number_end(lexer)) return finish(lexer, valid, NUMBER);
    // 127.0.0.1:4222, or upstream errors like 1.5h / 1.5GB (lenient).
    return finish_as_string(lexer, valid, &tok);
  }

  // 64KB, 1GiB, 2m (= 2,000,000), 8k ...  Anything after the suffix makes
  // the whole token a string: 0K1abc, 5e7bcd (nats-server #8263).
  if (!lexer->eof(lexer) && is_size_suffix(c)) {
    take(lexer, &tok);
    while (!lexer->eof(lexer) && is_size_suffix_tail(lexer->lookahead)) {
      take(lexer, &tok);
    }
    if (at_number_end(lexer)) return finish(lexer, valid, NUMBER);
    return finish_as_string(lexer, valid, &tok);
  }

  if (at_number_end(lexer)) return finish(lexer, valid, NUMBER);

  // 30s, 100ms, 1h, 3des ... are strings to the lexer (durations: see
  // finish_as_string).
  return finish_as_string(lexer, valid, &tok);
}

// lexBlock: '(' then everything up to a ')' that is alone on its line:
// preceded by '\n' and followed by '\n' or EOF.
static bool scan_block_string(TSLexer *lexer) {
  int32_t prev = lexer->lookahead;  // '('
  lexer->advance(lexer, false);
  while (!lexer->eof(lexer)) {
    int32_t c = lexer->lookahead;
    lexer->advance(lexer, false);
    if (c == ')' && prev == '\n' &&
        (lexer->eof(lexer) || lexer->lookahead == '\n')) {
      lexer->mark_end(lexer);
      lexer->result_symbol = BLOCK_STRING;
      return true;
    }
    prev = c;
  }
  return false;  // upstream: "Unexpected EOF processing block."
}

static bool scan_value(TSLexer *lexer, const bool *valid) {
  int32_t c = lexer->lookahead;
  switch (c) {
    case '"': case '\'': case '[': case '{':
    case ']': case '}': case ',': case ';':
      return false;
    case '(':
      return valid[BLOCK_STRING] && scan_block_string(lexer);
    default:
      break;
  }

  if (c == '-' || is_digit(c)) return scan_number_or_string(lexer, valid);

  int32_t buf[WORD_BUF];
  int len = 0;
  consume_unquoted(lexer, buf, &len);
  if (len == 0) return false;

  if (c == '$') {
    // parse.go lookupVariable: a "variable" named 2a$... is a bcrypt hash,
    // and is used as a literal string.  Case-sensitive, as upstream.
    if (len >= 4 && buf[1] == '2' && buf[2] == 'a' && buf[3] == '$') {
      return finish(lexer, valid, BARE_STRING);
    }
    return finish(lexer, valid, VARIABLE_REFERENCE);
  }
  if (len <= 5 && is_boolean_word(buf, len)) {
    return finish(lexer, valid, BOOLEAN);
  }
  return finish(lexer, valid, BARE_STRING);
}

static bool scan_key(TSLexer *lexer) {
  switch (lexer->lookahead) {
    case '"': case '\'': case '{': case '}': case '[': case ']':
    case ',': case ';': case '=': case ':': case '(': case ')':
      return false;
    default:
      break;
  }

  int32_t buf[WORD_BUF];
  int len = 0;
  while (!lexer->eof(lexer) && !ends_key(lexer->lookahead)) {
    if (len < WORD_BUF) buf[len] = lexer->lookahead;
    len++;
    lexer->advance(lexer, false);
  }
  if (len == 0) return false;
  lexer->mark_end(lexer);

  // keyCheckKeyword: `include` followed by whitespace is the include
  // directive.  Let the grammar's include_keyword token have it.
  if (word_is(buf, len, "include") &&
      (lexer->lookahead == ' ' || lexer->lookahead == '\t')) {
    return false;
  }

  lexer->result_symbol = IDENTIFIER;
  return true;
}

void *tree_sitter_nats_server_conf_external_scanner_create(void) {
  return NULL;
}

void tree_sitter_nats_server_conf_external_scanner_destroy(void *p) {}

unsigned tree_sitter_nats_server_conf_external_scanner_serialize(
    void *p, char *buf) {
  return 0;
}

void tree_sitter_nats_server_conf_external_scanner_deserialize(
    void *p, const char *buf, unsigned len) {}

bool tree_sitter_nats_server_conf_external_scanner_scan(
    void *payload, TSLexer *lexer, const bool *valid_symbols) {
  // Skip whitespace ourselves: the internal lexer's skipping does not
  // re-invoke the external scanner.
  while (!lexer->eof(lexer) && is_space(lexer->lookahead)) {
    lexer->advance(lexer, true);
  }
  if (lexer->eof(lexer)) return false;

  // In error recovery every symbol is valid; key rules are the better guess.
  bool key_position = valid_symbols[IDENTIFIER];
  bool value_position = !key_position && valid_symbols[BARE_STRING];

  // lexKeyEnd: one '=' or ':' may follow a key.  Once it has been taken,
  // a further ':' or '=' starts the value (`listen: :4222`, `a = =b`).
  if ((lexer->lookahead == '=' && valid_symbols[KEY_SEP_EQUAL]) ||
      (lexer->lookahead == ':' && valid_symbols[KEY_SEP_COLON])) {
    lexer->result_symbol =
        lexer->lookahead == '=' ? KEY_SEP_EQUAL : KEY_SEP_COLON;
    lexer->advance(lexer, false);
    lexer->mark_end(lexer);
    return true;
  }

  if (valid_symbols[COMMENT] && lexer->lookahead == '#') {
    consume_line(lexer);
    lexer->mark_end(lexer);
    lexer->result_symbol = COMMENT;
    return true;
  }

  if (lexer->lookahead == '/') {
    lexer->advance(lexer, false);
    if (valid_symbols[COMMENT] && lexer->lookahead == '/') {
      consume_line(lexer);
      lexer->mark_end(lexer);
      lexer->result_symbol = COMMENT;
      return true;
    }
    // A single '/' starts an ordinary key or value (paths, mostly).
    if (key_position) {
      while (!lexer->eof(lexer) && !ends_key(lexer->lookahead)) {
        lexer->advance(lexer, false);
      }
      lexer->mark_end(lexer);
      lexer->result_symbol = IDENTIFIER;
      return true;
    }
    if (value_position) return finish_as_string(lexer, valid_symbols, NULL);
    return false;
  }

  if (key_position) return scan_key(lexer);
  if (value_position) return scan_value(lexer, valid_symbols);
  return false;
}
