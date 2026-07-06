/**
 * @file Tree Sitter Grammar for Justfiles
 * @author Bo
 * @license MIT
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

export default grammar({
  name: "just",

  rules: {
    // TODO: add the actual grammar rules
    source_file: $ => "hello"
  }
});
