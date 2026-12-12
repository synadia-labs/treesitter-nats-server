/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

// Tree-sitter grammar for NATS server configuration files.
//
// The only authority on this syntax is nats-server's own lexer and parser,
// conf/lex.go and conf/parse.go.  Comments below name the lex.go state
// functions that each rule follows.  Before changing anything, read
// .claude/skills/sync-with-nats-server/SKILL.md.
//
// Summary of what conf/lex.go accepts:
// - # and // line comments
// - key/value pairs separated by =, :, or just whitespace (lexKeyEnd)
// - keys: bare (anything up to whitespace, = or :) or quoted with " or '
// - blocks { ... } with optional separator, and a top-level { ... } wrapper
// - statements ended by newline, ';' or ','
// - values: "double" (escapes) and 'single' (raw) quoted strings, raw block
//   strings ( ... ) closed by ')' alone on a line, unquoted strings, booleans,
//   integers with size suffixes, floats, ISO 8601 Zulu datetimes, unquoted
//   strings shaped like Go durations (our own duration node), $variables,
//   arrays and maps
// - include directives

module.exports = grammar({
  name: "nats_server_conf",

  extras: ($) => [/\s/],

  // External tokens handled by src/scanner.c, which mirrors the
  // context-sensitive rules of conf/lex.go:
  externals: ($) => [
    $.bare_string, // unquoted string value (lexString)
    $.comment, // # and // comments
    $.identifier, // unquoted key (lexKey)
    $.boolean, // true/false/yes/no/on/off, any case (isBool)
    $.number, // integer or float (lexNumberOrDateOrStringOrIP)
    $.datetime, // 2024-01-15T12:00:00Z (lexDateAfterYear)
    $.variable_reference, // $NAME (isVariable)
    $.block_string, // ( ... ) raw block (lexBlock)
    // The key separators are external so the scanner knows whether one is
    // still expected: `listen: :4222` has a value that starts with ':'.
    "=",
    ":",
    // An unquoted value shaped like a Go duration (30s, 1h30m, 100ms).  The
    // lexer calls it a string; option handlers parse it with
    // time.ParseDuration.  A separate node lets editors highlight it.
    $.duration,
  ],

  rules: {
    // lexTop: statements, comments, ';' and ',' terminators, and an
    // optional { ... } wrapper (so plain JSON is a valid config).
    source_file: ($) =>
      repeat(choice($._statement, $.comment, $.block, ";", ",")),

    _statement: ($) =>
      choice($.include_directive, $.block_definition, $.pair),

    // ---------------------------------------------------------------
    // Include directive: include ./path/to/file.conf
    // keyCheckKeyword: the keyword is case-insensitive and must be followed
    // by whitespace (the scanner enforces that).
    // ---------------------------------------------------------------
    include_directive: ($) =>
      seq(
        field("keyword", alias(/[iI][nN][cC][lL][uU][dD][eE]/, $.include_keyword)),
        field("path", $.string)
      ),

    // ---------------------------------------------------------------
    // Keys: bare identifiers or quoted keys (lexKeyStart, lexMapKeyStart)
    // ---------------------------------------------------------------
    _key: ($) =>
      choice(
        $.identifier,
        alias($._double_quoted_string, $.quoted_key),
        alias($._single_quoted_string, $.quoted_key)
      ),

    // ---------------------------------------------------------------
    // Block definition: key [= | :] { ... }
    // ---------------------------------------------------------------
    block_definition: ($) =>
      prec(
        1,
        seq(
          field("name", $._key),
          optional(choice("=", ":")),
          field("body", $.block)
        )
      ),

    // lexMapKeyStart / lexMapValueEnd: entries end with newline, ',' or ';'
    block: ($) =>
      seq("{", repeat(choice($._statement, $.comment, ",", ";")), "}"),

    // ---------------------------------------------------------------
    // Key-value pair: key [= | : | whitespace] value   (lexKeyEnd)
    // ---------------------------------------------------------------
    pair: ($) =>
      seq(
        field("key", $._key),
        optional(choice("=", ":")),
        field("value", $._value)
      ),

    // ---------------------------------------------------------------
    // Values (lexValue)
    // ---------------------------------------------------------------
    _value: ($) =>
      choice(
        $.string,
        $.number,
        $.boolean,
        $.datetime,
        $.duration,
        $.variable_reference,
        $.array
      ),

    string: ($) =>
      choice(
        $._double_quoted_string,
        $._single_quoted_string,
        $.bare_string,
        $.block_string
      ),

    // lexDubQuotedString: escapes \t \n \r \" \\ \xHH
    _double_quoted_string: ($) =>
      token(seq('"', repeat(choice(/[^"\\]/, /\\./)), '"')),

    // lexQuotedString: no escapes at all
    _single_quoted_string: ($) => token(seq("'", /[^']*/, "'")),

    // lexArrayValue / lexArrayValueEnd: values end with ',' or newline;
    // comments are allowed between values.
    array: ($) =>
      seq("[", repeat(choice($._array_value, ",", $.comment)), "]"),

    _array_value: ($) => choice($._value, $.block),
  },
});
