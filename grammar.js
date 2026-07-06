/**
 * @file Tree-sitter grammar for justfiles
 * @author Bo Lopker <blopker@23.works>
 * @license MIT
 * @see {@link https://github.com/casey/just/blob/master/GRAMMAR.md}
 *
 * This grammar is written against just's actual lexer and parser
 * (src/lexer.rs, src/parser.rs at master), which are the source of truth.
 * GRAMMAR.md is descriptive and lags the implementation; notable
 * implementation behaviors covered here that GRAMMAR.md omits:
 *
 * - Newlines are insignificant inside `()`, `[]`, `{}`, and `{{ }}`.
 * - `{{{{` in recipe text is an escape for a literal `{{`.
 * - Keywords are contextual: `alias`, `set`, `if`, ... are valid recipe,
 *   variable, and parameter names.
 * - Format strings: f"..{{expr}}.." in all four quote styles.
 * - Shell-expanded strings: x"..." / x'...'.
 * - `eager NAME := ...` and `unexport NAME`.
 * - `else if` chains.
 * - Attributes take expression arguments and `key=value` arguments, and can
 *   precede any item.
 * - Cooked string escapes include \u{...} and escaped newlines.
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

const PREC = {
  OR: 1, // ||
  AND: 2, // &&
  COMPARE: 3, // == != =~ !~
  JOIN: 4, // + ++ /
  UNARY: 5, // ! (and leading / at JOIN level)
  CALL: 6,
};

// Word-shaped keywords that may also be used as names (just's keywords are
// contextual; e.g. a recipe or variable may be named `alias` or `if`).
const KEYWORDS = [
  "alias",
  "assert",
  "eager",
  "else",
  "export",
  "false",
  "if",
  "import",
  "mod",
  "set",
  "true",
  "unexport",
];

/**
 * One or more `rule`s separated by commas, no trailing comma.
 * @param {RuleOrLiteral} rule
 */
function commaSep1(rule) {
  return seq(rule, repeat(seq(",", rule)));
}

/**
 * One or more `rule`s separated by commas, optional trailing comma.
 * @param {RuleOrLiteral} rule
 */
function commaSep1Trailing(rule) {
  return seq(commaSep1(rule), optional(","));
}

export default grammar({
  name: "just",

  externals: ($) => [
    $._indent,
    $._dedent,
    $._newline,
    // A newline treated as plain whitespace because at least one of
    // ( [ { {{ is open. Listed in `extras`.
    $._ws_newline,
    $.text,
    $.line_prefix,
    // `#!` plus following horizontal whitespace; only valid at the start of
    // the file and at the start of a recipe body.
    $._shebang_start,
    $._fstring_content_dq,
    $._fstring_content_dq3,
    $._fstring_content_sq,
    $._fstring_content_sq3,
    "{{",
    "}}",
    "(",
    ")",
    "[",
    "]",
    "{",
    "}",
    $._error_sentinel,
  ],

  extras: ($) => [
    $._ws_newline,
    /[ \t]+/,
    $.comment,
    // Backslash-newline line continuation (lexer.rs lex_escape).
    token(/\\\r?\n[ \t]*/),
    /\ufeff/,
  ],

  word: ($) => $.identifier,

  supertypes: ($) => [$._expression],

  conflicts: ($) => [
    // Blank lines after a recipe header are shifted into the recipe when a
    // body follows and reduced to top-level blank lines otherwise.
    [$.recipe],
    // A leading keyword may equally be a name: `alias alias := x`,
    // `export: ...` (a recipe named export), `set shell` vs a recipe
    // named set, and so on. GLR resolves these within a token or two.
    [$._name, $.alias],
    [$._name, $.assignment],
    [$._name, $.unexport],
    [$._name, $.module],
    [$._name, $.setting],
  ],

  rules: {
    source_file: ($) =>
      seq(
        optional(seq($.shebang, $._newline)),
        repeat(choice($._item, $._newline)),
      ),

    _item: ($) =>
      choice(
        $.recipe,
        $.alias,
        $.assignment,
        $.unexport,
        $.import,
        $.module,
        $.setting,
        $.function_definition,
      ),

    // Any identifier, including contextual keywords used as names.
    _name: ($) =>
      choice($.identifier, ...KEYWORDS.map((kw) => alias(kw, $.identifier))),

    comment: (_) => token(prec(-1, /#[^\r\n]*/)),

    // ------------------------------------------------------------------
    // Items
    // ------------------------------------------------------------------

    // alias name := recipe::path
    alias: ($) =>
      seq(
        repeat($.attributes),
        "alias",
        field("name", $._name),
        ":=",
        field("target", $.namepath),
        $._newline,
      ),

    // [export|eager] name := expression
    assignment: ($) =>
      seq(
        repeat($.attributes),
        optional(choice("export", "eager")),
        field("name", $._name),
        ":=",
        field("value", $._expression),
        $._newline,
      ),

    // unexport name
    unexport: ($) =>
      seq(
        repeat($.attributes),
        "unexport",
        field("name", $._name),
        $._newline,
      ),

    // import '?'? 'path'
    import: ($) =>
      seq(
        repeat($.attributes),
        "import",
        optional("?"),
        field("path", $.string),
        $._newline,
      ),

    // mod '?'? name 'path'?
    module: ($) =>
      seq(
        repeat($.attributes),
        "mod",
        optional("?"),
        field("name", $._name),
        optional(field("path", $.string)),
        $._newline,
      ),

    // set name [:= value]
    //
    // Setting names are deliberately not enumerated: just adds settings
    // frequently and an unknown setting is a semantic error, not a parse
    // error.
    setting: ($) =>
      seq(
        repeat($.attributes),
        "set",
        field("name", $._name),
        optional(seq(":=", field("value", choice($.boolean, $._expression)))),
        $._newline,
      ),

    boolean: (_) => choice("true", "false"),

    // name(param, ...) := expression   (user-defined function)
    function_definition: ($) =>
      seq(
        repeat($.attributes),
        field("name", $.identifier),
        "(",
        optional(commaSep1Trailing($.parameter)),
        ")",
        ":=",
        field("body", $._expression),
        $._newline,
      ),

    // ------------------------------------------------------------------
    // Attributes: [private, group('ci'), doc: 'text', arg('x', long='xx')]
    // ------------------------------------------------------------------

    attributes: ($) =>
      seq("[", commaSep1($.attribute), "]", repeat1($._newline)),

    attribute: ($) =>
      seq(
        field("name", $.identifier),
        optional(
          choice(
            seq(":", field("argument", $._expression)),
            seq("(", commaSep1Trailing($._attribute_argument), ")"),
          ),
        ),
      ),

    _attribute_argument: ($) =>
      choice(field("argument", $._expression), $.keyword_argument),

    keyword_argument: ($) =>
      seq(
        field("name", $.identifier),
        "=",
        field("value", $._expression),
      ),

    // ------------------------------------------------------------------
    // Recipes
    // ------------------------------------------------------------------

    recipe: ($) =>
      seq(
        repeat($.attributes),
        optional("@"),
        field("name", $._name),
        repeat($.parameter),
        optional($.variadic_parameter),
        ":",
        repeat($.dependency),
        optional(seq("&&", repeat1($.dependency))),
        $._newline,
        // Blank lines may separate the header from the body; they belong to
        // the recipe only when an indented body actually follows (the seq
        // requires recipe_body, so this branch dies otherwise).
        optional(seq(repeat($._newline), field("body", $.recipe_body))),
      ),

    parameter: ($) =>
      seq(
        optional("$"),
        field("name", $._name),
        optional(seq("=", field("default", $._value))),
      ),

    variadic_parameter: ($) => seq(choice("*", "+"), $.parameter),

    dependency: ($) =>
      choice(
        field("name", $.namepath),
        seq(
          optional("*"),
          "(",
          field("name", $.namepath),
          repeat($._dependency_argument),
          ")",
        ),
      ),

    _dependency_argument: ($) => choice($._expression, $.starred_argument),

    starred_argument: ($) => seq("*", $._value),

    // recipe::in::submodule
    namepath: ($) => seq($._name, repeat(seq("::", $._name))),

    // ------------------------------------------------------------------
    // Recipe bodies (external scanner territory)
    // ------------------------------------------------------------------

    recipe_body: ($) =>
      seq(
        $._indent,
        optional(seq(field("shebang", $.shebang), $._newline)),
        repeat(choice($.recipe_line, $._newline)),
        $._dedent,
      ),

    recipe_line: ($) =>
      seq(
        choice(
          seq($.line_prefix, repeat($._line_fragment)),
          repeat1($._line_fragment),
        ),
        $._newline,
      ),

    _line_fragment: ($) => choice($.text, $.interpolation),

    interpolation: ($) => seq("{{", $._expression, "}}"),

    // #!/usr/bin/env -S bash -eu  → (shebang (language))
    shebang: ($) =>
      seq(
        alias($._shebang_start, "#!"),
        optional(
          choice(
            seq(
              token.immediate(/[^ \t\r\n]*\//),
              optional(seq("env", repeat(/-[^ \t\r\n]+/))),
              optional(alias($.identifier, $.language)),
              optional(token(prec(-1, /[^\r\n]+/))),
            ),
            seq(
              alias(
                token.immediate(prec(-1, /[^ \t\r\n/][^ \t\r\n]*/)),
                $.language,
              ),
              optional(token(prec(-1, /[^\r\n]+/))),
            ),
          ),
        ),
      ),

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    _expression: ($) =>
      choice(
        $.binary_expression,
        $.unary_expression,
        $.if_expression,
        $.assert_expression,
        $._value,
      ),

    _value: ($) =>
      choice(
        $.function_call,
        $.identifier,
        $.string,
        $.format_string,
        $.backtick,
        $.list,
        $.parenthesized_expression,
      ),

    binary_expression: ($) => {
      /** @type {[Function, number, RuleOrLiteral][]} */
      const table = [
        [prec.right, PREC.OR, "||"],
        [prec.right, PREC.AND, "&&"],
        [prec.left, PREC.COMPARE, choice("==", "!=", "=~", "!~")],
        [prec.right, PREC.JOIN, choice("+", "++", "/")],
      ];
      return choice(
        ...table.map(([fn, p, operator]) =>
          fn(
            p,
            seq(
              field("left", $._expression),
              field("operator", operator),
              field("right", $._expression),
            ),
          ),
        ),
      );
    },

    unary_expression: ($) =>
      choice(
        // Logical not: binds to a single value.
        prec(
          PREC.UNARY,
          seq(
            field("operator", "!"),
            field("operand", choice($._value, $.unary_expression)),
          ),
        ),
        // Leading slash: absolute path join, `/ "etc" / "fstab"`.
        prec.right(
          PREC.JOIN,
          seq(field("operator", "/"), field("operand", $._expression)),
        ),
      ),

    if_expression: ($) =>
      seq(
        "if",
        field("condition", $._expression),
        "{",
        field("consequence", $._expression),
        "}",
        optional(
          seq(
            "else",
            choice(
              field("alternative", $.if_expression),
              seq("{", field("alternative", $._expression), "}"),
            ),
          ),
        ),
      ),

    assert_expression: ($) =>
      seq(
        "assert",
        "(",
        field("condition", $._expression),
        optional(seq(",", field("message", $._expression))),
        ")",
      ),

    function_call: ($) =>
      prec(
        PREC.CALL,
        seq(
          field("name", $.identifier),
          "(",
          optional(field("arguments", $.arguments)),
          ")",
        ),
      ),

    arguments: ($) => commaSep1Trailing($._expression),

    parenthesized_expression: ($) => seq("(", $._expression, ")"),

    list: ($) => seq("[", optional(commaSep1Trailing($._expression)), "]"),

    // ------------------------------------------------------------------
    // Strings
    // ------------------------------------------------------------------

    // 'raw', '''raw indented''', "cooked", """cooked indented""",
    // each with an optional x prefix for shell expansion. All strings may
    // contain literal newlines.
    string: ($) =>
      choice(
        seq(
          choice("'", "x'"),
          optional(
            alias(token.immediate(prec(1, /[^']+/)), $.string_content),
          ),
          "'",
        ),
        seq(
          choice("'''", "x'''"),
          repeat(
            choice(
              alias(token.immediate(prec(1, /[^']+/)), $.string_content),
              alias(token.immediate(prec(-1, /'{1,2}/)), $.string_content),
            ),
          ),
          "'''",
        ),
        seq(
          choice('"', 'x"'),
          repeat(
            choice(
              alias(token.immediate(prec(1, /[^"\\]+/)), $.string_content),
              $.escape_sequence,
            ),
          ),
          '"',
        ),
        seq(
          choice('"""', 'x"""'),
          repeat(
            choice(
              alias(token.immediate(prec(1, /[^"\\]+/)), $.string_content),
              alias(token.immediate(prec(-1, /"{1,2}/)), $.string_content),
              $.escape_sequence,
            ),
          ),
          '"""',
        ),
      ),

    // f"hello {{name}}", in all four quote styles. Raw variants do not
    // process escapes.
    format_string: ($) =>
      choice(
        seq(
          'f"',
          repeat(
            choice(
              alias($._fstring_content_dq, $.string_content),
              $.escape_sequence,
              $.interpolation,
            ),
          ),
          '"',
        ),
        seq(
          'f"""',
          repeat(
            choice(
              alias($._fstring_content_dq3, $.string_content),
              $.escape_sequence,
              $.interpolation,
            ),
          ),
          '"""',
        ),
        seq(
          "f'",
          repeat(
            choice(
              alias($._fstring_content_sq, $.string_content),
              $.interpolation,
            ),
          ),
          "'",
        ),
        seq(
          "f'''",
          repeat(
            choice(
              alias($._fstring_content_sq3, $.string_content),
              $.interpolation,
            ),
          ),
          "'''",
        ),
      ),

    escape_sequence: (_) =>
      token.immediate(prec(1, /\\(u\{[0-9a-fA-F]+\}|\r?\n|[^\r\n])/)),

    // `command` and ```command```; evaluated by the shell.
    backtick: ($) =>
      choice(
        seq(
          "`",
          optional(
            alias(token.immediate(prec(1, /[^`]+/)), $.command_content),
          ),
          "`",
        ),
        seq(
          "```",
          repeat(
            choice(
              alias(token.immediate(prec(1, /[^`]+/)), $.command_content),
              alias(token.immediate(prec(-1, /`{1,2}/)), $.command_content),
            ),
          ),
          "```",
        ),
      ),

    identifier: (_) => /[a-zA-Z_][a-zA-Z0-9_-]*/,
  },
});
