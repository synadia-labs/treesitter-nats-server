; Local variable scoping for NATS server configuration files
;
; conf/parse.go: any key = value pair defines a variable visible in its own
; block and in nested blocks; lookups fall back to parent scopes and then to
; the environment.  Variables are never expanded inside quoted strings.

(source_file) @local.scope
(block) @local.scope

(pair
  key: (identifier) @local.definition)

(variable_reference) @local.reference
