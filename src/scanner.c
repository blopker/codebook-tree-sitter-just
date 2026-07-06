// External scanner for the just grammar.
//
// Responsibilities:
//
// - Recipe bodies: INDENT/DEDENT (a single level; just has no nesting),
//   TEXT fragments, line prefixes (@ - @- -@), blank lines, and the
//   {{{{ escape for a literal {{.
// - Newline significance: just's lexer treats newlines as plain whitespace
//   while any of ( [ { {{ is open (lexer.rs lex_eol / lex_line_start). The
//   scanner owns those delimiter tokens so it can track the open depth and
//   emit WS_NEWLINE (an extra) instead of NEWLINE inside delimiters.
// - Format string content: f"..{{expr}}.." needs "text up to {{ or the
//   closing quote, where {{{{ stays literal", which a regex without
//   lookahead cannot express.
// - Shebang starts: `#!` is only special at the start of the file and of a
//   recipe body's first line; elsewhere `#...` is a comment and body text
//   owns everything.
// - A zero-width NEWLINE at EOF so files without a trailing newline parse.

#include "tree_sitter/parser.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum TokenType {
  INDENT,
  DEDENT,
  NEWLINE,
  WS_NEWLINE,
  TEXT,
  LINE_PREFIX,
  SHEBANG_START,
  FSTRING_CONTENT_DQ,
  FSTRING_CONTENT_DQ3,
  FSTRING_CONTENT_SQ,
  FSTRING_CONTENT_SQ3,
  INTERP_START,
  INTERP_END,
  PAREN_L,
  PAREN_R,
  BRACKET_L,
  BRACKET_R,
  BRACE_L,
  BRACE_R,
  ERROR_SENTINEL,
};

// Longer leading whitespace than this and we decline to parse a body.
#define MAX_INDENT 64

typedef struct {
  // Number of currently open ( [ { {{ delimiters.
  uint32_t delim_depth;
  uint8_t indent_len;
  bool in_body;
  // The zero-width NEWLINE at EOF must be emitted at most once, or blank
  // body lines (`line: NEWLINE`) would repeat forever.
  bool eof_newline_emitted;
  char indent[MAX_INDENT];
} Scanner;

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip_char(TSLexer *lexer) { lexer->advance(lexer, true); }

static inline bool is_hspace(int32_t c) { return c == ' ' || c == '\t'; }

// Scan a TEXT fragment of a recipe body line. `have` is true when the
// caller already consumed characters that belong to this fragment.
// Emits TEXT, or INTERP_START when the fragment begins with {{.
static bool scan_text(Scanner *s, TSLexer *lexer, const bool *valid,
                      bool have) {
  lexer->mark_end(lexer);
  for (;;) {
    int32_t c = lexer->lookahead;
    if (lexer->eof(lexer) || c == '\n') {
      break;
    }
    if (c == '\r') {
      advance(lexer);
      if (lexer->lookahead == '\n') {
        break; // \r\n terminates the line; \r stays outside the token
      }
      have = true;
      lexer->mark_end(lexer);
      continue; // lone \r is just text
    }
    if (c == '{') {
      advance(lexer);
      if (lexer->lookahead != '{') {
        have = true;
        lexer->mark_end(lexer);
        continue; // single { is text
      }
      if (have) {
        break; // emit the text collected so far; {{ starts the next fragment
      }
      advance(lexer); // second {
      if (lexer->lookahead == '{') {
        advance(lexer); // third
        if (lexer->lookahead == '{') {
          // {{{{ escapes a literal {{ (lexer.rs INTERPOLATION_ESCAPE)
          advance(lexer);
          have = true;
          lexer->mark_end(lexer);
          continue;
        }
        // {{{x is an error in just; treat the braces as an interpolation
        // start so parsing can continue.
        if (valid[INTERP_START]) {
          lexer->mark_end(lexer);
          s->delim_depth++;
          lexer->result_symbol = INTERP_START;
          return true;
        }
        return false;
      }
      if (valid[INTERP_START]) {
        lexer->mark_end(lexer);
        s->delim_depth++;
        lexer->result_symbol = INTERP_START;
        return true;
      }
      return false;
    }
    advance(lexer);
    have = true;
    lexer->mark_end(lexer);
  }
  if (have && valid[TEXT]) {
    lexer->result_symbol = TEXT;
    return true;
  }
  return false;
}

// `#!` plus trailing horizontal whitespace. The caller checked that the
// lookahead is '#'.
static bool scan_shebang_start(Scanner *s, TSLexer *lexer, const bool *valid,
                               bool body) {
  advance(lexer);
  if (lexer->lookahead != '!') {
    if (body) {
      // A body line starting with '#' is ordinary text.
      return scan_text(s, lexer, valid, true);
    }
    return false; // ordinary comment; the internal lexer owns it
  }
  advance(lexer);
  while (is_hspace(lexer->lookahead)) {
    advance(lexer);
  }
  lexer->result_symbol = SHEBANG_START;
  return true;
}

// Start of a line inside a recipe body (column 0).
static bool scan_body_line_start(Scanner *s, TSLexer *lexer,
                                 const bool *valid) {
  uint32_t matched = 0;
  while (matched < s->indent_len &&
         lexer->lookahead == (int32_t)(unsigned char)s->indent[matched]) {
    skip_char(lexer);
    matched++;
  }

  if (matched < s->indent_len) {
    // The body indent is broken: blank line, dedent, or inconsistent
    // indentation (just errors on the latter; we dedent and let the parser
    // produce a contained error).
    while (is_hspace(lexer->lookahead)) {
      skip_char(lexer);
    }
    if (lexer->lookahead == '\r') {
      skip_char(lexer);
      if (lexer->lookahead == '\n' && valid[NEWLINE]) {
        advance(lexer);
        lexer->result_symbol = NEWLINE;
        return true;
      }
      return false;
    }
    if (lexer->lookahead == '\n') {
      if (!valid[NEWLINE]) {
        return false;
      }
      advance(lexer);
      lexer->result_symbol = NEWLINE;
      return true;
    }
    if (valid[DEDENT]) {
      s->in_body = false;
      s->indent_len = 0;
      lexer->result_symbol = DEDENT;
      return true;
    }
    return false;
  }

  // Full indent prefix present; dispatch on the first content character.
  int32_t c = lexer->lookahead;
  if (valid[SHEBANG_START] && c == '#') {
    return scan_shebang_start(s, lexer, valid, true);
  }
  if (valid[LINE_PREFIX] && (c == '@' || c == '-')) {
    advance(lexer);
    if ((c == '@' && lexer->lookahead == '-') ||
        (c == '-' && lexer->lookahead == '@')) {
      advance(lexer);
    }
    lexer->result_symbol = LINE_PREFIX;
    return true;
  }

  // Whitespace deeper than the indent is literal text, unless the whole
  // line is blank.
  bool saw_ws = false;
  while (is_hspace(lexer->lookahead)) {
    advance(lexer);
    saw_ws = true;
  }
  if (lexer->lookahead == '\r') {
    advance(lexer);
    if (lexer->lookahead == '\n' && valid[NEWLINE]) {
      advance(lexer);
      lexer->result_symbol = NEWLINE;
      return true;
    }
    return scan_text(s, lexer, valid, true);
  }
  if (lexer->lookahead == '\n') {
    if (!valid[NEWLINE]) {
      return false;
    }
    advance(lexer);
    lexer->result_symbol = NEWLINE;
    return true;
  }
  if (lexer->eof(lexer)) {
    if (valid[NEWLINE] && !s->eof_newline_emitted) {
      s->eof_newline_emitted = true;
      lexer->result_symbol = NEWLINE;
      return true;
    }
    if (valid[DEDENT]) {
      s->in_body = false;
      s->indent_len = 0;
      lexer->result_symbol = DEDENT;
      return true;
    }
    return false;
  }
  return scan_text(s, lexer, valid, saw_ws);
}

// Content of a format string, up to an interpolation, an escape (cooked
// kinds only), or the closing delimiter. {{{{ stays literal content.
static bool scan_fstring(Scanner *s, TSLexer *lexer, const bool *valid,
                         int which) {
  const int32_t quote = which <= 1 ? '"' : '\'';
  const bool triple = which == 1 || which == 3;
  const bool cooked = which <= 1;
  bool have = false;
  lexer->mark_end(lexer);
  for (;;) {
    int32_t c = lexer->lookahead;
    if (lexer->eof(lexer)) {
      break;
    }
    if (cooked && c == '\\') {
      break; // the internal escape_sequence token takes over
    }
    if (c == quote) {
      if (!triple) {
        break;
      }
      advance(lexer);
      if (lexer->lookahead == quote) {
        advance(lexer);
        if (lexer->lookahead == quote) {
          break; // closing triple quote; token ends before it (mark_end)
        }
      }
      have = true;
      lexer->mark_end(lexer);
      continue; // one or two quotes are content
    }
    if (c == '{') {
      advance(lexer);
      if (lexer->lookahead != '{') {
        have = true;
        lexer->mark_end(lexer);
        continue;
      }
      if (have) {
        break;
      }
      advance(lexer);
      if (lexer->lookahead == '{') {
        advance(lexer);
        if (lexer->lookahead == '{') {
          advance(lexer); // {{{{ escape
          have = true;
          lexer->mark_end(lexer);
          continue;
        }
      }
      if (valid[INTERP_START]) {
        lexer->mark_end(lexer);
        s->delim_depth++;
        lexer->result_symbol = INTERP_START;
        return true;
      }
      return false;
    }
    advance(lexer);
    have = true;
    lexer->mark_end(lexer);
  }
  if (have) {
    lexer->result_symbol = FSTRING_CONTENT_DQ + which;
    return true;
  }
  return false;
}

static bool scan(Scanner *s, TSLexer *lexer, const bool *valid) {
  const bool error = valid[ERROR_SENTINEL];

  // Probe for the start of a recipe body. Handles only the current line;
  // blank lines before the body are emitted as NEWLINE (the grammar shifts
  // them into the recipe when a body follows).
  if (!error && valid[INDENT] && !s->in_body &&
      lexer->get_column(lexer) == 0) {
    char buf[MAX_INDENT];
    uint32_t len = 0;
    while (is_hspace(lexer->lookahead)) {
      // Indents deeper than MAX_INDENT are clamped: the recorded prefix is
      // the body indent and surplus whitespace on later lines becomes text.
      if (len < MAX_INDENT) {
        buf[len++] = (char)lexer->lookahead;
      }
      skip_char(lexer);
    }
    bool blank = lexer->lookahead == '\n' || lexer->lookahead == '\r';
    if (!blank && !lexer->eof(lexer) && len > 0) {
      memcpy(s->indent, buf, len);
      s->indent_len = (uint8_t)len;
      s->in_body = true;
      lexer->result_symbol = INDENT;
      return true; // zero-width; the indent itself was skipped
    }
    // Not a body start. Blank lines and EOF are handled below; a
    // non-indented line belongs to the next item.
  }

  if (!error && s->in_body) {
    if (lexer->get_column(lexer) == 0) {
      if (valid[TEXT] || valid[NEWLINE] || valid[DEDENT] ||
          valid[LINE_PREFIX] || valid[SHEBANG_START]) {
        return scan_body_line_start(s, lexer, valid);
      }
      // Column 0 but no body tokens are valid: we are inside a multi-line
      // interpolation; fall through to generic handling.
    } else if (valid[TEXT]) {
      int32_t c = lexer->lookahead;
      if (valid[SHEBANG_START] && c == '#') {
        // First line of a body, right after INDENT.
        return scan_shebang_start(s, lexer, valid, true);
      }
      if (valid[LINE_PREFIX] && (c == '@' || c == '-')) {
        // First line of a body, right after INDENT.
        advance(lexer);
        if ((c == '@' && lexer->lookahead == '-') ||
            (c == '-' && lexer->lookahead == '@')) {
          advance(lexer);
        }
        lexer->result_symbol = LINE_PREFIX;
        return true;
      }
      if (!lexer->eof(lexer) && c != '\n' && c != '\r') {
        return scan_text(s, lexer, valid, false);
      }
      // Line end: fall through to NEWLINE/EOF handling.
    }
  }

  if (!error) {
    int which = -1;
    if (valid[FSTRING_CONTENT_DQ]) {
      which = 0;
    } else if (valid[FSTRING_CONTENT_DQ3]) {
      which = 1;
    } else if (valid[FSTRING_CONTENT_SQ]) {
      which = 2;
    } else if (valid[FSTRING_CONTENT_SQ3]) {
      which = 3;
    }
    if (which >= 0 && scan_fstring(s, lexer, valid, which)) {
      return true;
    }
    // Closing quotes and escapes are internal tokens; fall through.
  }

  // Generic handling: horizontal whitespace is skippable from here on.
  while (is_hspace(lexer->lookahead)) {
    skip_char(lexer);
  }

  if (lexer->eof(lexer)) {
    if (valid[NEWLINE] && !s->eof_newline_emitted) {
      s->eof_newline_emitted = true;
      lexer->result_symbol = NEWLINE;
      return true;
    }
    if (valid[DEDENT] && s->in_body) {
      s->in_body = false;
      s->indent_len = 0;
      lexer->result_symbol = DEDENT;
      return true;
    }
    return false;
  }

  int32_t c = lexer->lookahead;

  if (c == '\n' || c == '\r') {
    bool as_newline = valid[NEWLINE];
    bool as_ws = valid[WS_NEWLINE] && s->delim_depth > 0;
    if (!as_newline && !as_ws) {
      return false;
    }
    if (c == '\r') {
      advance(lexer);
      if (lexer->lookahead != '\n') {
        return false;
      }
    }
    advance(lexer);
    lexer->result_symbol = as_newline ? NEWLINE : WS_NEWLINE;
    return true;
  }

  if (!error && valid[SHEBANG_START] && c == '#') {
    // Start of the source file.
    return scan_shebang_start(s, lexer, valid, false);
  }

  switch (c) {
    case '(':
      if (valid[PAREN_L]) {
        advance(lexer);
        s->delim_depth++;
        lexer->result_symbol = PAREN_L;
        return true;
      }
      break;
    case ')':
      if (valid[PAREN_R]) {
        advance(lexer);
        if (s->delim_depth > 0) {
          s->delim_depth--;
        }
        lexer->result_symbol = PAREN_R;
        return true;
      }
      break;
    case '[':
      if (valid[BRACKET_L]) {
        advance(lexer);
        s->delim_depth++;
        lexer->result_symbol = BRACKET_L;
        return true;
      }
      break;
    case ']':
      if (valid[BRACKET_R]) {
        advance(lexer);
        if (s->delim_depth > 0) {
          s->delim_depth--;
        }
        lexer->result_symbol = BRACKET_R;
        return true;
      }
      break;
    case '{':
      if (valid[INTERP_START]) {
        advance(lexer);
        if (lexer->lookahead == '{') {
          advance(lexer);
          s->delim_depth++;
          lexer->result_symbol = INTERP_START;
          return true;
        }
        if (valid[BRACE_L]) {
          s->delim_depth++;
          lexer->result_symbol = BRACE_L;
          return true;
        }
        return false;
      }
      if (valid[BRACE_L]) {
        advance(lexer);
        s->delim_depth++;
        lexer->result_symbol = BRACE_L;
        return true;
      }
      break;
    case '}':
      // A single } (closing an if-expression) is never valid at the same
      // time as }}, so prefer the innermost delimiter.
      if (valid[BRACE_R]) {
        advance(lexer);
        if (s->delim_depth > 0) {
          s->delim_depth--;
        }
        lexer->result_symbol = BRACE_R;
        return true;
      }
      if (valid[INTERP_END]) {
        advance(lexer);
        if (lexer->lookahead != '}') {
          return false;
        }
        advance(lexer);
        if (s->delim_depth > 0) {
          s->delim_depth--;
        }
        lexer->result_symbol = INTERP_END;
        return true;
      }
      break;
    default:
      break;
  }

  return false;
}

// ---------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------

void *tree_sitter_just_external_scanner_create(void) {
  Scanner *s = (Scanner *)calloc(1, sizeof(Scanner));
  return s;
}

void tree_sitter_just_external_scanner_destroy(void *payload) {
  free(payload);
}

unsigned tree_sitter_just_external_scanner_serialize(void *payload,
                                                     char *buffer) {
  Scanner *s = (Scanner *)payload;
  unsigned n = 0;
  buffer[n++] = (char)s->in_body;
  buffer[n++] = (char)s->eof_newline_emitted;
  buffer[n++] = (char)(s->delim_depth & 0xff);
  buffer[n++] = (char)((s->delim_depth >> 8) & 0xff);
  buffer[n++] = (char)s->indent_len;
  memcpy(buffer + n, s->indent, s->indent_len);
  n += s->indent_len;
  return n;
}

void tree_sitter_just_external_scanner_deserialize(void *payload,
                                                   const char *buffer,
                                                   unsigned length) {
  Scanner *s = (Scanner *)payload;
  memset(s, 0, sizeof(Scanner));
  if (length < 5) {
    return;
  }
  s->in_body = buffer[0];
  s->eof_newline_emitted = buffer[1];
  s->delim_depth =
      (uint8_t)buffer[2] | ((uint32_t)(uint8_t)buffer[3] << 8);
  s->indent_len = (uint8_t)buffer[4];
  if (s->indent_len > MAX_INDENT || 5u + s->indent_len > length) {
    s->indent_len = 0;
    s->in_body = false;
    return;
  }
  memcpy(s->indent, buffer + 5, s->indent_len);
}

bool tree_sitter_just_external_scanner_scan(void *payload, TSLexer *lexer,
                                            const bool *valid_symbols) {
  return scan((Scanner *)payload, lexer, valid_symbols);
}
