((comment) @injection.content
  (#set! injection.language "comment"))

; Recipe bodies without a shebang run in the configured shell; bash is the
; closest common default.
((recipe_body
  !shebang) @injection.content
  (#set! injection.language "bash"))

; Shebang recipes run in the interpreter named by the shebang.
((recipe_body
  (shebang
    (language) @injection.language)) @injection.content)

; Backtick expressions evaluate in the shell.
((backtick
  (command_content) @injection.content)
  (#set! injection.language "bash"))
