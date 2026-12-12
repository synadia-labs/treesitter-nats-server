; Syntax highlighting queries for NATS server configuration files

; Comments
(comment) @comment

; Include directive keyword
(include_keyword) @keyword

; Block names (cluster, jetstream, tls, etc.)
(block_definition
  name: (identifier) @type)
(block_definition
  name: (quoted_key) @type)

; Key names in pairs
(pair
  key: (identifier) @property)
(pair
  key: (quoted_key) @property)

; Strings
(string) @string

; Numbers, and durations such as 30s (unquoted strings to the lexer)
(number) @number
(duration) @number

; ISO 8601 datetimes
(datetime) @constant

; Booleans
(boolean) @constant.builtin

; Variable references ($VAR)
(variable_reference) @variable

; Punctuation
"{" @punctuation.bracket
"}" @punctuation.bracket
"[" @punctuation.bracket
"]" @punctuation.bracket

"=" @punctuation.delimiter
":" @punctuation.delimiter
"," @punctuation.delimiter
";" @punctuation.delimiter
