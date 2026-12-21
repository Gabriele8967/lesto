#include "LanguageProfile.h"

#include "LanguageDetector.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>

namespace {

IndentRules makeBraceIndent(int tabWidth = 4, bool useTabs = false)
{
    IndentRules r;
    r.useTabs = useTabs;
    r.tabWidth = tabWidth;
    r.increaseAfterChars = {QStringLiteral("{"), QStringLiteral("("), QStringLiteral("[")};
    r.decreaseOnChars = {QStringLiteral("}"), QStringLiteral(")"), QStringLiteral("]")};
    return r;
}

IndentRules makePythonIndent()
{
    IndentRules r;
    r.tabWidth = 4;
    r.increaseAfterChars = {QStringLiteral(":"), QStringLiteral("("), QStringLiteral("["), QStringLiteral("{")};
    r.decreaseOnChars = {QStringLiteral(")"), QStringLiteral("]"), QStringLiteral("}")};
    r.decreaseOnKeywords = {QStringLiteral("else"), QStringLiteral("elif"), QStringLiteral("except"),
                            QStringLiteral("finally"), QStringLiteral("case")};
    r.dedentAfterKeywords = {QStringLiteral("return"), QStringLiteral("break"), QStringLiteral("continue"),
                             QStringLiteral("pass"), QStringLiteral("raise")};
    return r;
}

IndentRules makeShellIndent()
{
    IndentRules r;
    r.tabWidth = 4;
    r.increaseAfterChars = {QStringLiteral("{"), QStringLiteral("(")};
    r.increaseAfterPatterns = {
        QStringLiteral("\\b(then|do)\\s*$"),
        QStringLiteral("\\bcase\\b.*\\bin\\s*$"),
        QStringLiteral("^\\s*(else|elif\\b.*\\bthen)\\s*$"),
    };
    r.decreaseOnChars = {QStringLiteral("}"), QStringLiteral(")")};
    r.decreaseOnKeywords = {QStringLiteral("else"), QStringLiteral("elif"), QStringLiteral("fi"),
                            QStringLiteral("done"), QStringLiteral("esac")};
    return r;
}

IndentRules makeRubyIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.increaseAfterChars = {QStringLiteral("{"), QStringLiteral("("), QStringLiteral("[")};
    r.increaseAfterPatterns = {
        QStringLiteral("^\\s*(def|class|module|if|unless|while|until|for|case|begin|else|elsif|when|rescue|ensure)\\b"),
        QStringLiteral("\\bdo(\\s*\\|[^|]*\\|)?\\s*$"),
    };
    r.decreaseOnChars = {QStringLiteral("}"), QStringLiteral(")"), QStringLiteral("]")};
    r.decreaseOnKeywords = {QStringLiteral("end"), QStringLiteral("else"), QStringLiteral("elsif"),
                            QStringLiteral("when"), QStringLiteral("rescue"), QStringLiteral("ensure")};
    return r;
}

IndentRules makeLuaIndent()
{
    IndentRules r;
    r.tabWidth = 4;
    r.increaseAfterChars = {QStringLiteral("{"), QStringLiteral("(")};
    r.increaseAfterPatterns = {
        QStringLiteral("\\b(then|do|repeat|else)\\s*$"),
        QStringLiteral("\\bfunction\\b[^\\n]*\\)\\s*$"),
    };
    r.decreaseOnChars = {QStringLiteral("}"), QStringLiteral(")")};
    r.decreaseOnKeywords = {QStringLiteral("end"), QStringLiteral("else"), QStringLiteral("elseif"),
                            QStringLiteral("until")};
    return r;
}

IndentRules makeLatexIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.latexEnvs = true;
    r.increaseAfterChars = {QStringLiteral("{")};
    r.decreaseOnChars = {QStringLiteral("}")};
    return r;
}

IndentRules makeHtmlXmlIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.htmlXmlTags = true;
    return r;
}

IndentRules makeYamlIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.increaseAfterChars = {QStringLiteral(":")};
    return r;
}

IndentRules makeMakefileIndent()
{
    IndentRules r;
    r.useTabs = true;
    r.tabWidth = 4;
    r.increaseAfterChars = {QStringLiteral(":")};
    r.increaseAfterPatterns = {QStringLiteral("^\\s*(ifeq|ifneq|ifdef|ifndef|else)\\b")};
    r.decreaseOnKeywords = {QStringLiteral("else"), QStringLiteral("endif")};
    return r;
}

IndentRules makeCMakeIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.increaseAfterChars = {QStringLiteral("(")};
    r.increaseAfterPatterns = {
        QStringLiteral("^\\s*(if|elseif|else|foreach|while|function|macro)\\s*\\("),
    };
    r.decreaseOnChars = {QStringLiteral(")")};
    r.decreaseOnKeywords = {QStringLiteral("else"), QStringLiteral("elseif"), QStringLiteral("endif"),
                            QStringLiteral("endforeach"), QStringLiteral("endwhile"),
                            QStringLiteral("endfunction"), QStringLiteral("endmacro")};
    return r;
}

IndentRules makeHaskellIndent()
{
    IndentRules r;
    r.tabWidth = 2;
    r.increaseAfterChars = {QStringLiteral("{"), QStringLiteral("("), QStringLiteral("[")};
    r.increaseAfterPatterns = {QStringLiteral("\\b(where|do|of|let|then|else)\\s*$"), QStringLiteral("=\\s*$")};
    r.decreaseOnChars = {QStringLiteral("}"), QStringLiteral(")"), QStringLiteral("]")};
    return r;
}

IndentRules makePlainIndent(int tabWidth = 4)
{
    IndentRules r;
    r.tabWidth = tabWidth;
    r.autoClose = false;
    return r;
}

} // namespace

LanguageRegistry &LanguageRegistry::instance()
{
    static LanguageRegistry reg;
    return reg;
}

LanguageRegistry::LanguageRegistry()
{
    initBuiltins();
    QSettings s;
    m_recent = s.value(QStringLiteral("languages/recent")).toStringList();
    if (m_recent.isEmpty())
        m_recent = {QStringLiteral("c"), QStringLiteral("python"), QStringLiteral("rust"), QStringLiteral("latex")};
    reloadUserProfiles();
}

void LanguageRegistry::initBuiltins()
{
    m_builtins.clear();

    // 1. C
    {
        LanguageProfile p;
        p.id = "c";
        p.label = "C";
        p.extensions = {".c", ".h"};
        p.aliases = {"c", "c11", "c17"};
        p.defaultExtension = ".c";
        p.highlight = "c";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"auto", "break", "case", "const", "continue", "default", "do", "else", "enum", "extern",
                      "for", "goto", "if", "inline", "register", "restrict", "return", "sizeof", "static", "struct",
                      "switch", "typedef", "union", "volatile", "while", "_Bool", "_Static_assert", "NULL"};
        p.types = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
                   "size_t", "ssize_t", "int32_t", "int64_t", "uint32_t", "uint64_t", "bool", "FILE"};
        p.templateCode =
            "#include <stdio.h>\n\n"
            "int main(void) {\n"
            "    printf(\"Ciao da C!\\n\");\n"
            "    return 0;\n"
            "}\n";
        p.runSteps = {
            {"cc", {"-std=c17", "-Wall", "-Wextra", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"clangd", {"--background-index=false"}, "c"};
        m_builtins.push_back(p);
    }

    // 2. C++
    {
        LanguageProfile p;
        p.id = "cpp";
        p.label = "C++";
        p.extensions = {".cpp", ".cc", ".cxx", ".hpp", ".hh", ".hxx", ".inl"};
        p.aliases = {"cpp", "c++", "cxx", "cc"};
        p.defaultExtension = ".cpp";
        p.highlight = "cpp";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"alignas", "alignof", "auto", "break", "case", "catch", "class", "concept", "const",
                      "constexpr", "consteval", "continue", "co_await", "co_return", "co_yield", "decltype",
                      "default", "delete", "do", "else", "enum", "explicit", "export", "extern", "false", "for",
                      "friend", "goto", "if", "inline", "mutable", "namespace", "new", "noexcept", "nullptr",
                      "operator", "override", "final", "private", "protected", "public", "requires", "return",
                      "sizeof", "static", "static_assert", "struct", "switch", "template", "this", "throw",
                      "true", "try", "typedef", "typename", "union", "using", "virtual", "volatile", "while"};
        p.types = {"void", "bool", "char", "int", "long", "short", "float", "double", "size_t",
                   "std", "string", "vector", "map", "unordered_map", "unique_ptr", "shared_ptr", "optional"};
        p.templateCode =
            "#include <iostream>\n\n"
            "int main() {\n"
            "    std::cout << \"Ciao da C++!\\n\";\n"
            "    return 0;\n"
            "}\n";
        p.runSteps = {
            {"c++", {"-std=c++20", "-Wall", "-Wextra", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"clangd", {"--background-index=false"}, "cpp"};
        m_builtins.push_back(p);
    }

    // 3. Rust
    {
        LanguageProfile p;
        p.id = "rust";
        p.label = "Rust";
        p.extensions = {".rs"};
        p.aliases = {"rust", "rs"};
        p.defaultExtension = ".rs";
        p.highlight = "rust";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.nestedBlockComments = true;
        p.supportsRawStrings = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"as", "async", "await", "break", "const", "continue", "crate", "dyn", "else", "enum",
                      "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop", "match", "mod", "move",
                      "mut", "pub", "ref", "return", "self", "Self", "static", "struct", "super", "trait",
                      "true", "type", "unsafe", "use", "where", "while"};
        p.types = {"bool", "char", "str", "i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32", "u64",
                   "u128", "usize", "f32", "f64", "String", "Vec", "Option", "Result", "Box", "Rc", "Arc", "Some", "None", "Ok", "Err"};
        p.templateCode =
            "fn main() {\n"
            "    println!(\"Ciao da Rust!\");\n"
            "}\n";
        p.runSteps = {
            {"rustc", {"--edition=2021", "{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        p.languageServer = {"rust-analyzer", {}, "rust"};
        m_builtins.push_back(p);
    }

    // 4. Go (usa tabulazioni per convenzione gofmt!)
    {
        LanguageProfile p;
        p.id = "go";
        p.label = "Go";
        p.extensions = {".go"};
        p.aliases = {"go", "golang"};
        p.defaultExtension = ".go";
        p.highlight = "go";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsBacktickStrings = true;
        p.indent = makeBraceIndent(4, true);
        p.keywords = {"break", "case", "chan", "const", "continue", "default", "defer", "else", "fallthrough",
                      "for", "func", "go", "goto", "if", "import", "interface", "map", "package", "range",
                      "return", "select", "struct", "switch", "type", "var", "true", "false", "nil", "iota"};
        p.types = {"bool", "byte", "complex64", "complex128", "error", "float32", "float64", "int", "int8",
                   "int16", "int32", "int64", "rune", "string", "uint", "uint8", "uint16", "uint32", "uint64",
                   "uintptr", "any", "comparable"};
        p.templateCode =
            "package main\n\n"
            "import \"fmt\"\n\n"
            "func main() {\n"
            "\tfmt.Println(\"Ciao da Go!\")\n"
            "}\n";
        p.runSteps = {
            {"go", {"run", "{file}"}, "{fileDir}"}
        };
        p.languageServer = {"gopls", {}, "go"};
        m_builtins.push_back(p);
    }

    // 5. Python
    {
        LanguageProfile p;
        p.id = "python";
        p.label = "Python";
        p.extensions = {".py", ".pyw", ".pyi"};
        p.shebangNames = {"python", "python3", "pypy", "pypy3"};
        p.aliases = {"python", "python3", "py"};
        p.defaultExtension = ".py";
        p.highlight = "python";
        p.lineComment = "#";
        p.supportsTripleQuotes = true;
        p.indent = makePythonIndent();
        p.keywords = {"False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
                      "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
                      "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return",
                      "try", "while", "with", "yield", "match", "case"};
        p.types = {"int", "float", "str", "bool", "list", "dict", "set", "tuple", "bytes", "object",
                   "range", "len", "print", "input", "enumerate", "zip", "map", "filter", "Exception", "self"};
        p.templateCode =
            "def main() -> None:\n"
            "    print(\"Ciao da Python!\")\n\n\n"
            "if __name__ == \"__main__\":\n"
            "    main()\n";
        p.runSteps = {
            {"python3", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"pyright-langserver", {"--stdio"}, "python"};
        m_builtins.push_back(p);
    }

    // 6. LaTeX
    {
        LanguageProfile p;
        p.id = "latex";
        p.label = "LaTeX";
        p.extensions = {".tex", ".ltx", ".sty", ".cls", ".bib"};
        p.aliases = {"latex", "tex", "plaintex"};
        p.defaultExtension = ".tex";
        p.highlight = "latex";
        p.lineComment = "%";
        p.indent = makeLatexIndent();
        p.isLatex = true;
        p.templateCode =
            "\\documentclass[11pt]{article}\n"
            "\\usepackage[utf8]{inputenc}\n"
            "\\usepackage[italian]{babel}\n"
            "\\usepackage{amsmath,amssymb}\n\n"
            "\\title{Titolo}\n"
            "\\author{}\n"
            "\\date{\\today}\n\n"
            "\\begin{document}\n"
            "\\maketitle\n\n"
            "\\section{Introduzione}\n\n"
            "\\end{document}\n";
        p.languageServer = {"texlab", {}, "latex"};
        m_builtins.push_back(p);
    }

    // 7. Java
    {
        LanguageProfile p;
        p.id = "java";
        p.label = "Java";
        p.extensions = {".java"};
        p.aliases = {"java"};
        p.defaultExtension = ".java";
        p.highlight = "java";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"abstract", "assert", "break", "case", "catch", "class", "const", "continue", "default",
                      "do", "else", "enum", "extends", "final", "finally", "for", "goto", "if", "implements",
                      "import", "instanceof", "interface", "native", "new", "package", "private", "protected",
                      "public", "record", "return", "sealed", "static", "strictfp", "super", "switch",
                      "synchronized", "this", "throw", "throws", "transient", "try", "var", "volatile",
                      "while", "yield", "permits", "true", "false", "null"};
        p.types = {"void", "boolean", "byte", "char", "short", "int", "long", "float", "double",
                   "String", "Object", "Integer", "Long", "Double", "Boolean", "List", "Map", "Set",
                   "ArrayList", "HashMap", "Optional", "System"};
        p.templateCode =
            "public class Main {\n"
            "    public static void main(String[] args) {\n"
            "        System.out.println(\"Ciao da Java!\");\n"
            "    }\n"
            "}\n";
        p.runSteps = {
            {"javac", {"-d", "{outDir}", "{file}"}, "{fileDir}"},
            {"java", {"-cp", "{outDir}", "{fileBase}"}, "{fileDir}"}
        };
        p.languageServer = {"jdtls", {}, "java"};
        m_builtins.push_back(p);
    }

    // 8. Kotlin
    {
        LanguageProfile p;
        p.id = "kotlin";
        p.label = "Kotlin";
        p.extensions = {".kt", ".kts"};
        p.aliases = {"kotlin", "kt"};
        p.defaultExtension = ".kt";
        p.highlight = "kotlin";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.nestedBlockComments = true;
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"abstract", "actual", "annotation", "as", "break", "by", "catch", "class", "companion",
                      "const", "constructor", "continue", "crossinline", "data", "do", "else", "enum", "expect",
                      "external", "false", "final", "finally", "for", "fun", "get", "if", "import", "in",
                      "infix", "init", "inline", "inner", "interface", "internal", "is", "lateinit", "noinline",
                      "null", "object", "open", "operator", "out", "override", "package", "private", "protected",
                      "public", "reified", "return", "sealed", "set", "super", "suspend", "tailrec", "this",
                      "throw", "true", "try", "typealias", "typeof", "val", "var", "vararg", "when", "where", "while"};
        p.types = {"Unit", "Any", "Nothing", "Boolean", "Byte", "Short", "Int", "Long", "Float", "Double",
                   "Char", "String", "Array", "List", "MutableList", "Map", "Set", "Pair", "Triple"};
        p.templateCode =
            "fun main() {\n"
            "    println(\"Ciao da Kotlin!\")\n"
            "}\n";
        p.runSteps = {
            {"kotlinc", {"{file}", "-include-runtime", "-d", "{outBinary}.jar"}, "{fileDir}"},
            {"java", {"-jar", "{outBinary}.jar"}, "{fileDir}"}
        };
        p.languageServer = {"kotlin-language-server", {}, "kotlin"};
        m_builtins.push_back(p);
    }

    // 9. C#
    {
        LanguageProfile p;
        p.id = "csharp";
        p.label = "C#";
        p.extensions = {".cs"};
        p.aliases = {"csharp", "cs", "c#"};
        p.defaultExtension = ".cs";
        p.highlight = "csharp";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"abstract", "as", "async", "await", "base", "break", "case", "catch", "checked", "class",
                      "const", "continue", "default", "delegate", "do", "else", "enum", "event", "explicit",
                      "extern", "false", "finally", "fixed", "for", "foreach", "goto", "if", "implicit", "in",
                      "interface", "internal", "is", "lock", "namespace", "new", "null", "operator", "out",
                      "override", "params", "partial", "private", "protected", "public", "readonly", "record",
                      "ref", "return", "sealed", "sizeof", "stackalloc", "static", "struct", "switch", "this",
                      "throw", "true", "try", "typeof", "unchecked", "unsafe", "using", "var", "virtual",
                      "volatile", "when", "where", "while", "yield"};
        p.types = {"void", "bool", "byte", "sbyte", "char", "decimal", "double", "float", "int", "uint",
                   "long", "ulong", "short", "ushort", "object", "string", "dynamic", "List", "Dictionary",
                   "Task", "Console"};
        p.templateCode =
            "using System;\n\n"
            "class Program {\n"
            "    static void Main() {\n"
            "        Console.WriteLine(\"Ciao da C#!\");\n"
            "    }\n"
            "}\n";
        p.runSteps = {
            {"dotnet", {"run"}, "{projectDir}"}
        };
        p.languageServer = {"omnisharp", {"--languageserver"}, "csharp"};
        m_builtins.push_back(p);
    }

    // 10. PHP
    {
        LanguageProfile p;
        p.id = "php";
        p.label = "PHP";
        p.extensions = {".php", ".phtml"};
        p.shebangNames = {"php"};
        p.aliases = {"php"};
        p.defaultExtension = ".php";
        p.highlight = "php";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"abstract", "and", "as", "break", "callable", "case", "catch", "class", "clone", "const",
                      "continue", "declare", "default", "do", "echo", "else", "elseif", "empty", "enddeclare",
                      "endfor", "endforeach", "endif", "endswitch", "endwhile", "enum", "eval", "exit", "extends",
                      "final", "finally", "fn", "for", "foreach", "function", "global", "goto", "if", "implements",
                      "include", "include_once", "instanceof", "insteadof", "interface", "isset", "list", "match",
                      "namespace", "new", "or", "print", "private", "protected", "public", "readonly", "require",
                      "require_once", "return", "static", "switch", "throw", "trait", "try", "unset", "use",
                      "var", "while", "xor", "yield", "true", "false", "null"};
        p.types = {"int", "float", "string", "bool", "array", "object", "mixed", "void", "never", "iterable", "self", "parent"};
        p.templateCode =
            "<?php\n"
            "echo \"Ciao da PHP!\\n\";\n";
        p.runSteps = {
            {"php", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"intelephense", {"--stdio"}, "php"};
        m_builtins.push_back(p);
    }

    // 11. Lua
    {
        LanguageProfile p;
        p.id = "lua";
        p.label = "Lua";
        p.extensions = {".lua"};
        p.shebangNames = {"lua", "luajit"};
        p.aliases = {"lua"};
        p.defaultExtension = ".lua";
        p.highlight = "lua";
        p.lineComment = "--";
        p.blockCommentStart = "--[[";
        p.blockCommentEnd = "]]";
        p.indent = makeLuaIndent();
        p.keywords = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto",
                      "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"};
        p.types = {"print", "pairs", "ipairs", "next", "type", "tonumber", "tostring", "require",
                   "table", "string", "math", "io", "os", "coroutine", "pcall", "xpcall", "error", "assert", "self"};
        p.templateCode = "print(\"Ciao da Lua!\")\n";
        p.runSteps = {
            {"lua", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"lua-language-server", {}, "lua"};
        m_builtins.push_back(p);
    }

    // 12. Perl
    {
        LanguageProfile p;
        p.id = "perl";
        p.label = "Perl";
        p.extensions = {".pl", ".pm", ".t"};
        p.shebangNames = {"perl"};
        p.aliases = {"perl", "pl"};
        p.defaultExtension = ".pl";
        p.highlight = "perl";
        p.lineComment = "#";
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"BEGIN", "END", "and", "cmp", "continue", "default", "defined", "do", "else", "elsif",
                      "eq", "eval", "for", "foreach", "ge", "given", "goto", "gt", "if", "last", "le", "local",
                      "lt", "my", "ne", "next", "no", "not", "or", "our", "package", "redo", "require", "return",
                      "say", "state", "sub", "undef", "unless", "until", "use", "when", "while", "xor"};
        p.types = {"strict", "warnings", "print", "printf", "chomp", "push", "pop", "shift", "unshift",
                   "split", "join", "keys", "values", "map", "grep", "sort", "open", "close", "die", "warn", "scalar"};
        p.templateCode =
            "#!/usr/bin/env perl\n"
            "use strict;\n"
            "use warnings;\n"
            "print \"Ciao da Perl!\\n\";\n";
        p.runSteps = {
            {"perl", {"{file}"}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 13. R
    {
        LanguageProfile p;
        p.id = "r";
        p.label = "R";
        p.extensions = {".R", ".r", ".Rmd"};
        p.shebangNames = {"Rscript", "r"};
        p.aliases = {"r", "rlang"};
        p.defaultExtension = ".R";
        p.highlight = "r";
        p.lineComment = "#";
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"if", "else", "repeat", "while", "function", "for", "in", "next", "break",
                      "TRUE", "FALSE", "NULL", "Inf", "NaN", "NA", "NA_integer_", "NA_real_", "NA_character_",
                      "library", "require", "return"};
        p.types = {"numeric", "integer", "character", "logical", "factor", "vector", "list", "matrix",
                   "data.frame", "tibble", "c", "seq", "rep", "length", "sum", "mean", "print", "cat", "paste"};
        p.templateCode = "cat(\"Ciao da R!\\n\")\n";
        p.runSteps = {
            {"Rscript", {"{file}"}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 14. Swift
    {
        LanguageProfile p;
        p.id = "swift";
        p.label = "Swift";
        p.extensions = {".swift"};
        p.shebangNames = {"swift"};
        p.aliases = {"swift"};
        p.defaultExtension = ".swift";
        p.highlight = "swift";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.nestedBlockComments = true;
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"actor", "any", "as", "associatedtype", "async", "await", "break", "case", "catch",
                      "class", "continue", "default", "defer", "deinit", "do", "else", "enum", "extension",
                      "fallthrough", "false", "fileprivate", "for", "func", "guard", "if", "import", "in",
                      "indirect", "infix", "init", "inout", "internal", "is", "lazy", "let", "mutating",
                      "nil", "nonmutating", "open", "operator", "optional", "override", "postfix", "prefix",
                      "private", "protocol", "public", "repeat", "rethrows", "return", "self", "Self", "some",
                      "static", "struct", "subscript", "super", "switch", "throw", "throws", "true", "try",
                      "typealias", "var", "weak", "where", "while"};
        p.types = {"Void", "Bool", "Int", "Int8", "Int16", "Int32", "Int64", "UInt", "Float", "Double",
                   "Character", "String", "Array", "Dictionary", "Set", "Optional", "Result", "Error"};
        p.templateCode = "print(\"Ciao da Swift!\")\n";
        p.runSteps = {
            {"swift", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"sourcekit-lsp", {}, "swift"};
        m_builtins.push_back(p);
    }

    // 15. Dart
    {
        LanguageProfile p;
        p.id = "dart";
        p.label = "Dart";
        p.extensions = {".dart"};
        p.shebangNames = {"dart"};
        p.aliases = {"dart"};
        p.defaultExtension = ".dart";
        p.highlight = "dart";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"abstract", "as", "assert", "async", "await", "base", "break", "case", "catch", "class",
                      "const", "continue", "covariant", "default", "deferred", "do", "dynamic", "else", "enum",
                      "export", "extends", "extension", "external", "factory", "false", "final", "finally",
                      "for", "Function", "get", "hide", "if", "implements", "import", "in", "interface", "is",
                      "late", "library", "mixin", "new", "null", "on", "operator", "part", "required", "rethrow",
                      "return", "sealed", "set", "show", "static", "super", "switch", "sync", "this", "throw",
                      "true", "try", "typedef", "var", "void", "when", "while", "with", "yield"};
        p.types = {"int", "double", "num", "bool", "String", "List", "Map", "Set", "Object", "Future",
                   "Stream", "Iterable", "Duration", "DateTime", "RegExp"};
        p.templateCode =
            "void main() {\n"
            "  print('Ciao da Dart!');\n"
            "}\n";
        p.runSteps = {
            {"dart", {"run", "{file}"}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 16. Scala
    {
        LanguageProfile p;
        p.id = "scala";
        p.label = "Scala";
        p.extensions = {".scala", ".sc"};
        p.shebangNames = {"scala"};
        p.aliases = {"scala"};
        p.defaultExtension = ".scala";
        p.highlight = "scala";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.nestedBlockComments = true;
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"abstract", "case", "catch", "class", "def", "derives", "do", "else", "end", "enum",
                      "export", "extends", "extension", "false", "final", "finally", "for", "forSome", "given",
                      "if", "implicit", "import", "inline", "lazy", "match", "new", "null", "object", "opaque",
                      "open", "override", "package", "private", "protected", "return", "sealed", "super", "then",
                      "this", "throw", "trait", "transparent", "true", "try", "type", "using", "val", "var",
                      "while", "with", "yield"};
        p.types = {"Unit", "Any", "AnyVal", "AnyRef", "Nothing", "Boolean", "Byte", "Short", "Int", "Long",
                   "Float", "Double", "Char", "String", "Option", "Some", "None", "Either", "List", "Seq",
                   "Vector", "Map", "Set", "Future"};
        p.templateCode =
            "object Main extends App {\n"
            "  println(\"Ciao da Scala!\")\n"
            "}\n";
        p.runSteps = {
            {"scala", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"metals", {}, "scala"};
        m_builtins.push_back(p);
    }

    // 17. Haskell
    {
        LanguageProfile p;
        p.id = "haskell";
        p.label = "Haskell";
        p.extensions = {".hs", ".lhs"};
        p.shebangNames = {"runhaskell", "runghc"};
        p.aliases = {"haskell", "hs"};
        p.defaultExtension = ".hs";
        p.highlight = "haskell";
        p.lineComment = "--";
        p.blockCommentStart = "{-";
        p.blockCommentEnd = "-}";
        p.nestedBlockComments = true;
        p.indent = makeHaskellIndent();
        p.keywords = {"as", "case", "class", "data", "default", "deriving", "do", "else", "forall", "foreign",
                      "hiding", "if", "import", "in", "infix", "infixl", "infixr", "instance", "let", "module",
                      "newtype", "of", "qualified", "then", "type", "where"};
        p.types = {"Int", "Integer", "Float", "Double", "Bool", "Char", "String", "IO", "Maybe", "Just",
                   "Nothing", "Either", "Left", "Right", "True", "False", "Eq", "Ord", "Show", "Read",
                   "Functor", "Applicative", "Monad"};
        p.templateCode =
            "main :: IO ()\n"
            "main = putStrLn \"Ciao da Haskell!\"\n";
        p.runSteps = {
            {"runghc", {"{file}"}, "{fileDir}"}
        };
        p.languageServer = {"haskell-language-server-wrapper", {"--lsp"}, "haskell"};
        m_builtins.push_back(p);
    }

    // 18. Assembly
    {
        LanguageProfile p;
        p.id = "assembly";
        p.label = "Assembly";
        p.extensions = {".s", ".S", ".asm", ".nasm"};
        p.aliases = {"assembly", "asm", "nasm", "gas"};
        p.defaultExtension = ".s";
        p.highlight = "assembly";
        p.lineComment = ";";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.caseInsensitiveKeywords = true;
        p.indent = makePlainIndent(4);
        p.indent.increaseAfterChars = {QStringLiteral(":")};
        p.keywords = {"mov", "movq", "movl", "movw", "movb", "movzx", "movsx", "lea", "leaq", "push", "pushq",
                      "pop", "popq", "add", "addq", "addl", "sub", "subq", "subl", "mul", "imul", "div", "idiv",
                      "inc", "dec", "neg", "not", "and", "or", "xor", "xorq", "xorl", "shl", "shr", "sar", "sal",
                      "cmp", "cmpq", "cmpl", "test", "jmp", "je", "jne", "jz", "jnz", "jg", "jge", "jl", "jle",
                      "ja", "jae", "jb", "jbe", "call", "callq", "ret", "retq", "nop", "syscall", "int", "hlt",
                      "ldr", "str", "bl", "bx", "svc", "section", "global", "extern", "db", "dw", "dd", "dq",
                      "equ", "times"};
        p.types = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "rip",
                   "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
                   "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp",
                   "ax", "bx", "cx", "dx", "al", "ah", "bl", "bh", "cl", "ch", "dl", "dh",
                   "x0", "x1", "x2", "x3", "x4", "sp", "lr", "pc", "byte", "word", "dword", "qword"};
        p.templateCode =
            ".global main\n"
            ".text\n"
            "main:\n"
            "    xor %eax, %eax\n"
            "    ret\n";
        p.runSteps = {
            {"cc", {"{file}", "-o", "{outBinary}"}, "{fileDir}"},
            {"{outBinary}", {}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 19. TOML
    {
        LanguageProfile p;
        p.id = "toml";
        p.label = "TOML";
        p.extensions = {".toml"};
        p.filenamePatterns = {"Cargo.toml", "pyproject.toml", "Pipfile"};
        p.aliases = {"toml"};
        p.defaultExtension = ".toml";
        p.highlight = "toml";
        p.lineComment = "#";
        p.supportsTripleQuotes = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"true", "false"};
        p.types = {"inf", "nan"};
        p.templateCode = "[package]\nname = \"esempio\"\nversion = \"0.1.0\"\n";
        m_builtins.push_back(p);
    }

    // 20. INI
    {
        LanguageProfile p;
        p.id = "ini";
        p.label = "INI";
        p.extensions = {".ini", ".cfg", ".conf", ".properties", ".desktop"};
        p.filenamePatterns = {".editorconfig", ".gitconfig", ".npmrc"};
        p.aliases = {"ini", "dosini", "conf", "cfg", "editorconfig"};
        p.defaultExtension = ".ini";
        p.highlight = "ini";
        p.lineComment = "#";
        p.indent = makePlainIndent(2);
        p.keywords = {"true", "false", "yes", "no", "on", "off"};
        m_builtins.push_back(p);
    }

    // 21. Makefile (usa tabulazioni per le ricette!)
    {
        LanguageProfile p;
        p.id = "makefile";
        p.label = "Makefile";
        p.extensions = {".mk", ".mak"};
        p.filenamePatterns = {"Makefile", "GNUmakefile", "makefile", "BSDmakefile", "*.mk"};
        p.aliases = {"make", "makefile", "gnumake"};
        p.defaultExtension = ".mk";
        p.highlight = "makefile";
        p.lineComment = "#";
        p.indent = makeMakefileIndent();
        p.keywords = {"ifeq", "ifneq", "ifdef", "ifndef", "else", "endif", "include", "-include", "sinclude",
                      "define", "endef", "export", "unexport", "override", "private", "vpath", ".PHONY",
                      ".DEFAULT_GOAL", ".SUFFIXES", ".PRECIOUS", ".SILENT"};
        p.types = {"wildcard", "patsubst", "subst", "strip", "findstring", "filter", "filter-out", "sort",
                   "dir", "notdir", "basename", "addsuffix", "addprefix", "shell", "foreach", "call", "eval", "info", "error"};
        p.templateCode =
            ".PHONY: all clean\n\n"
            "all:\n"
            "\t@echo \"Compilazione riuscita\"\n";
        p.runSteps = {
            {"make", {"-f", "{file}"}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 22. Dockerfile
    {
        LanguageProfile p;
        p.id = "dockerfile";
        p.label = "Dockerfile";
        p.extensions = {".dockerfile"};
        p.filenamePatterns = {"Dockerfile", "Dockerfile.*", "*.dockerfile", "Containerfile", "Containerfile.*"};
        p.aliases = {"dockerfile", "docker", "containerfile"};
        p.defaultExtension = ".dockerfile";
        p.highlight = "dockerfile";
        p.lineComment = "#";
        p.caseInsensitiveKeywords = true;
        p.indent = makePlainIndent(4);
        p.keywords = {"FROM", "AS", "RUN", "CMD", "LABEL", "MAINTAINER", "EXPOSE", "ENV", "ADD", "COPY",
                      "ENTRYPOINT", "VOLUME", "USER", "WORKDIR", "ARG", "ONBUILD", "STOPSIGNAL",
                      "HEALTHCHECK", "SHELL"};
        p.types = {"NONE", "INTERVAL", "TIMEOUT", "RETRIES", "START-PERIOD"};
        p.templateCode =
            "FROM ubuntu:24.04\n"
            "WORKDIR /app\n"
            "COPY . .\n"
            "CMD [\"bash\"]\n";
        m_builtins.push_back(p);
    }

    // 23. PowerShell
    {
        LanguageProfile p;
        p.id = "powershell";
        p.label = "PowerShell";
        p.extensions = {".ps1", ".psm1", ".psd1"};
        p.shebangNames = {"pwsh", "powershell"};
        p.aliases = {"powershell", "ps1", "pwsh"};
        p.defaultExtension = ".ps1";
        p.highlight = "powershell";
        p.lineComment = "#";
        p.blockCommentStart = "<#";
        p.blockCommentEnd = "#>";
        p.caseInsensitiveKeywords = true;
        p.indent = makeBraceIndent(4, false);
        p.keywords = {"begin", "break", "catch", "class", "continue", "data", "define", "do", "dynamicparam",
                      "else", "elseif", "end", "enum", "exit", "filter", "finally", "for", "foreach", "from",
                      "function", "hidden", "if", "in", "param", "process", "return", "static", "switch",
                      "throw", "trap", "try", "until", "using", "var", "while", "workflow"};
        p.types = {"string", "int", "long", "double", "bool", "array", "hashtable", "psobject", "void",
                   "Write-Output", "Write-Host", "Get-ChildItem", "Get-Content", "Set-Content", "ForEach-Object", "Where-Object"};
        p.templateCode = "Write-Output \"Ciao da PowerShell!\"\n";
        p.runSteps = {
            {"pwsh", {"-File", "{file}"}, "{fileDir}"}
        };
        m_builtins.push_back(p);
    }

    // 24. JavaScript
    {
        LanguageProfile p;
        p.id = "javascript";
        p.label = "JavaScript";
        p.extensions = {".js", ".mjs", ".cjs", ".jsx"};
        p.shebangNames = {"node", "nodejs", "deno", "bun"};
        p.aliases = {"javascript", "js", "jsx", "node"};
        p.defaultExtension = ".js";
        p.highlight = "javascript";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsBacktickStrings = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"async", "await", "break", "case", "catch", "class", "const", "continue", "debugger",
                      "default", "delete", "do", "else", "export", "extends", "false", "finally", "for",
                      "from", "function", "get", "if", "import", "in", "instanceof", "let", "new", "null",
                      "of", "return", "set", "static", "super", "switch", "this", "throw", "true", "try",
                      "typeof", "undefined", "var", "void", "while", "with", "yield"};
        p.types = {"Array", "Object", "String", "Number", "Boolean", "Map", "Set", "Promise", "Date",
                   "RegExp", "Error", "JSON", "Math", "Symbol", "BigInt", "console"};
        p.templateCode = "console.log(\"Ciao da JavaScript!\");\n";
        p.runSteps = {{"node", {"{file}"}, "{fileDir}"}};
        m_builtins.push_back(p);
    }

    // 25. TypeScript (usa GenericCodeLexer dedicato con parole chiave TS complete!)
    {
        LanguageProfile p;
        p.id = "typescript";
        p.label = "TypeScript";
        p.extensions = {".ts", ".tsx", ".mts", ".cts"};
        p.aliases = {"typescript", "ts", "tsx"};
        p.defaultExtension = ".ts";
        p.highlight = "typescript";
        p.lineComment = "//";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.supportsBacktickStrings = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"abstract", "as", "asserts", "async", "await", "break", "case", "catch", "class", "const",
                      "constructor", "continue", "declare", "default", "delete", "do", "else", "enum", "export",
                      "extends", "false", "finally", "for", "from", "function", "get", "if", "implements",
                      "import", "in", "infer", "instanceof", "interface", "is", "keyof", "let", "module",
                      "namespace", "new", "null", "of", "override", "private", "protected", "public", "readonly",
                      "return", "satisfies", "set", "static", "super", "switch", "this", "throw", "true", "try",
                      "type", "typeof", "undefined", "var", "while", "yield"};
        p.types = {"string", "number", "boolean", "void", "any", "unknown", "never", "object", "symbol",
                   "bigint", "Promise", "Array", "Record", "Partial", "Required", "Readonly", "Pick", "Omit",
                   "Map", "Set", "Date", "Error", "console"};
        p.templateCode =
            "const saluto: string = \"Ciao da TypeScript!\";\n"
            "console.log(saluto);\n";
        p.runSteps = {{"npx", {"tsx", "{file}"}, "{fileDir}"}};
        m_builtins.push_back(p);
    }

    // 26. Shell (Bash)
    {
        LanguageProfile p;
        p.id = "bash";
        p.label = "Shell (Bash)";
        p.extensions = {".sh", ".bash", ".zsh"};
        p.filenamePatterns = {".bashrc", ".bash_profile", ".bash_aliases", ".profile", ".zshrc", ".zprofile", "PKGBUILD"};
        p.shebangNames = {"bash", "sh", "zsh", "dash", "ash", "ksh"};
        p.aliases = {"bash", "sh", "shell", "zsh"};
        p.defaultExtension = ".sh";
        p.highlight = "bash";
        p.lineComment = "#";
        p.indent = makeShellIndent();
        p.keywords = {"if", "then", "else", "elif", "fi", "case", "esac", "for", "select", "while", "until",
                      "do", "done", "in", "function", "time", "coproc", "local", "export", "readonly", "declare",
                      "typeset", "unset", "return", "exit", "break", "continue", "shift", "trap", "set", "source"};
        p.types = {"echo", "printf", "read", "test", "cd", "pwd", "ls", "cp", "mv", "rm", "mkdir", "grep",
                   "sed", "awk", "find", "xargs", "true", "false"};
        p.templateCode = "#!/usr/bin/env bash\nset -euo pipefail\necho \"Ciao dalla shell!\"\n";
        p.runSteps = {{"bash", {"{file}"}, "{fileDir}"}};
        m_builtins.push_back(p);
    }

    // 27. Ruby
    {
        LanguageProfile p;
        p.id = "ruby";
        p.label = "Ruby";
        p.extensions = {".rb", ".rake", ".gemspec"};
        p.filenamePatterns = {"Rakefile", "Gemfile", "Vagrantfile", "Brewfile"};
        p.shebangNames = {"ruby"};
        p.aliases = {"ruby", "rb"};
        p.defaultExtension = ".rb";
        p.highlight = "ruby";
        p.lineComment = "#";
        p.indent = makeRubyIndent();
        p.keywords = {"BEGIN", "END", "alias", "and", "begin", "break", "case", "class", "def", "defined?",
                      "do", "else", "elsif", "end", "ensure", "false", "for", "if", "in", "module", "next",
                      "nil", "not", "or", "redo", "rescue", "retry", "return", "self", "super", "then", "true",
                      "undef", "unless", "until", "when", "while", "yield", "require", "require_relative",
                      "include", "extend", "attr_reader", "attr_writer", "attr_accessor", "private", "protected", "public"};
        p.types = {"String", "Integer", "Float", "Array", "Hash", "Symbol", "Object", "Class", "Module",
                   "Enumerable", "File", "Dir", "Time", "Regexp", "Exception", "puts", "print", "p"};
        p.templateCode = "puts \"Ciao da Ruby!\"\n";
        p.runSteps = {{"ruby", {"{file}"}, "{fileDir}"}};
        p.languageServer = {"ruby-lsp", {}, "ruby"};
        m_builtins.push_back(p);
    }

    // 28. SQL
    {
        LanguageProfile p;
        p.id = "sql";
        p.label = "SQL";
        p.extensions = {".sql"};
        p.aliases = {"sql", "pgsql", "sqlite", "mysql"};
        p.defaultExtension = ".sql";
        p.highlight = "sql";
        p.lineComment = "--";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.caseInsensitiveKeywords = true;
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET", "DELETE",
                      "CREATE", "ALTER", "DROP", "TABLE", "INDEX", "VIEW", "TRIGGER", "DATABASE", "SCHEMA",
                      "JOIN", "INNER", "LEFT", "RIGHT", "FULL", "OUTER", "CROSS", "ON", "USING", "AS",
                      "GROUP", "BY", "HAVING", "ORDER", "ASC", "DESC", "LIMIT", "OFFSET", "DISTINCT", "UNION",
                      "ALL", "EXCEPT", "INTERSECT", "AND", "OR", "NOT", "IN", "EXISTS", "BETWEEN", "LIKE",
                      "ILIKE", "IS", "NULL", "TRUE", "FALSE", "CASE", "WHEN", "THEN", "ELSE", "END", "PRIMARY",
                      "FOREIGN", "KEY", "REFERENCES", "UNIQUE", "CHECK", "DEFAULT", "CONSTRAINT", "BEGIN",
                      "COMMIT", "ROLLBACK", "TRANSACTION", "WITH", "RECURSIVE", "RETURNING"};
        p.types = {"INT", "INTEGER", "BIGINT", "SMALLINT", "SERIAL", "NUMERIC", "DECIMAL", "REAL", "DOUBLE",
                   "FLOAT", "BOOLEAN", "BOOL", "CHAR", "VARCHAR", "TEXT", "BLOB", "BYTEA", "DATE", "TIME",
                   "TIMESTAMP", "JSON", "JSONB", "UUID", "COUNT", "SUM", "AVG", "MIN", "MAX", "COALESCE"};
        p.templateCode = "SELECT 1;\n";
        m_builtins.push_back(p);
    }

    // 29. CMake
    {
        LanguageProfile p;
        p.id = "cmake";
        p.label = "CMake";
        p.extensions = {".cmake"};
        p.filenamePatterns = {"CMakeLists.txt", "*.cmake"};
        p.aliases = {"cmake"};
        p.defaultExtension = ".cmake";
        p.highlight = "cmake";
        p.lineComment = "#";
        p.indent = makeCMakeIndent();
        p.keywords = {"cmake_minimum_required", "project", "add_executable", "add_library", "target_link_libraries",
                      "target_include_directories", "find_package", "set", "option", "if", "elseif", "else",
                      "endif", "foreach", "endforeach", "while", "endwhile", "function", "endfunction",
                      "macro", "endmacro", "include", "add_subdirectory", "install", "message"};
        p.templateCode = "cmake_minimum_required(VERSION 3.21)\nproject(App LANGUAGES C CXX)\n";
        m_builtins.push_back(p);
    }

    // 30. JSON
    {
        LanguageProfile p;
        p.id = "json";
        p.label = "JSON";
        p.extensions = {".json", ".jsonc"};
        p.aliases = {"json", "jsonc"};
        p.defaultExtension = ".json";
        p.highlight = "json";
        p.indent = makeBraceIndent(2, false);
        p.keywords = {"true", "false", "null"};
        p.templateCode = "{\n  \n}\n";
        m_builtins.push_back(p);
    }

    // 31. YAML
    {
        LanguageProfile p;
        p.id = "yaml";
        p.label = "YAML";
        p.extensions = {".yaml", ".yml"};
        p.aliases = {"yaml", "yml"};
        p.defaultExtension = ".yaml";
        p.highlight = "yaml";
        p.lineComment = "#";
        p.indent = makeYamlIndent();
        p.keywords = {"true", "false", "null", "yes", "no"};
        m_builtins.push_back(p);
    }

    // 32. Markdown
    {
        LanguageProfile p;
        p.id = "markdown";
        p.label = "Markdown";
        p.extensions = {".md", ".markdown", ".mdx"};
        p.aliases = {"markdown", "md"};
        p.defaultExtension = ".md";
        p.highlight = "markdown";
        p.blockCommentStart = "<!--";
        p.blockCommentEnd = "-->";
        p.indent = makePlainIndent(2);
        p.templateCode = "# Titolo\n\n";
        m_builtins.push_back(p);
    }

    // 33. HTML
    {
        LanguageProfile p;
        p.id = "html";
        p.label = "HTML";
        p.extensions = {".html", ".htm"};
        p.aliases = {"html", "htm"};
        p.defaultExtension = ".html";
        p.highlight = "html";
        p.blockCommentStart = "<!--";
        p.blockCommentEnd = "-->";
        p.indent = makeHtmlXmlIndent();
        p.templateCode =
            "<!DOCTYPE html>\n"
            "<html lang=\"it\">\n"
            "<head><meta charset=\"utf-8\"><title></title></head>\n"
            "<body>\n"
            "</body>\n"
            "</html>\n";
        m_builtins.push_back(p);
    }

    // 34. CSS
    {
        LanguageProfile p;
        p.id = "css";
        p.label = "CSS";
        p.extensions = {".css", ".scss"};
        p.aliases = {"css", "scss"};
        p.defaultExtension = ".css";
        p.highlight = "css";
        p.blockCommentStart = "/*";
        p.blockCommentEnd = "*/";
        p.indent = makeBraceIndent(2, false);
        m_builtins.push_back(p);
    }

    // 35. XML
    {
        LanguageProfile p;
        p.id = "xml";
        p.label = "XML";
        p.extensions = {".xml", ".svg", ".xsd", ".xsl", ".ui", ".qrc"};
        p.aliases = {"xml", "svg"};
        p.defaultExtension = ".xml";
        p.highlight = "xml";
        p.blockCommentStart = "<!--";
        p.blockCommentEnd = "-->";
        p.indent = makeHtmlXmlIndent();
        p.templateCode = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        m_builtins.push_back(p);
    }

    // 36. Testo semplice
    {
        LanguageProfile p;
        p.id = "text";
        p.label = "Testo semplice";
        p.extensions = {".txt", ".log"};
        p.aliases = {"text", "txt", "plain", "plaintext"};
        p.defaultExtension = ".txt";
        p.highlight = "text";
        p.indent = makePlainIndent(4);
        m_builtins.push_back(p);
    }
}

QString LanguageRegistry::userProfilesDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/languages");
}

bool LanguageRegistry::parseProfileJson(const QJsonObject &obj, LanguageProfile &out, QString *error)
{
    const QString id = obj.value(QStringLiteral("id")).toString().trimmed();
    const QString label = obj.value(QStringLiteral("label")).toString().trimmed();
    if (id.isEmpty() || label.isEmpty()) {
        if (error)
            *error = QStringLiteral("Campi 'id' e 'label' obbligatori nel profilo JSON.");
        return false;
    }
    out = LanguageProfile{};
    out.id = id;
    out.label = label;
    out.isUserDefined = true;
    out.highlight = obj.value(QStringLiteral("highlight")).toString(id).trimmed();
    out.lineComment = obj.value(QStringLiteral("lineComment")).toString();
    out.blockCommentStart = obj.value(QStringLiteral("blockCommentStart")).toString();
    out.blockCommentEnd = obj.value(QStringLiteral("blockCommentEnd")).toString();
    out.templateCode = obj.value(QStringLiteral("template")).toString();
    out.isLatex = (out.id == QLatin1String("latex") || out.highlight == QLatin1String("latex"));
    out.indent = makeBraceIndent(4, false);

    auto readStrList = [&](const QString &key) {
        QStringList res;
        for (const QJsonValue &v : obj.value(key).toArray()) {
            const QString s = v.toString().trimmed();
            if (!s.isEmpty())
                res << s;
        }
        return res;
    };

    for (const QJsonValue &v : obj.value(QStringLiteral("extensions")).toArray()) {
        QString ext = v.toString().trimmed();
        if (!ext.isEmpty()) {
            if (!ext.startsWith('.'))
                ext.prepend('.');
            out.extensions << ext.toLower();
        }
    }
    if (!out.extensions.isEmpty())
        out.defaultExtension = out.extensions.first();
    out.filenamePatterns = readStrList(QStringLiteral("filenames"));
    out.shebangNames = readStrList(QStringLiteral("shebangs"));
    out.aliases = readStrList(QStringLiteral("aliases"));
    out.keywords = readStrList(QStringLiteral("keywords"));
    out.types = readStrList(QStringLiteral("types"));

    if (obj.contains(QStringLiteral("indent")) && obj.value(QStringLiteral("indent")).isObject()) {
        const QJsonObject ind = obj.value(QStringLiteral("indent")).toObject();
        out.indent.useTabs = ind.value(QStringLiteral("useTabs")).toBool(out.indent.useTabs);
        out.indent.tabWidth = qBound(1, ind.value(QStringLiteral("tabWidth")).toInt(out.indent.tabWidth), 16);
        auto readIndArr = [&](const QString &k, QStringList &target) {
            if (ind.contains(k) && ind.value(k).isArray()) {
                target.clear();
                for (const QJsonValue &v : ind.value(k).toArray())
                    target << v.toString();
            }
        };
        readIndArr(QStringLiteral("increaseAfterChars"), out.indent.increaseAfterChars);
        readIndArr(QStringLiteral("increaseAfterPatterns"), out.indent.increaseAfterPatterns);
        readIndArr(QStringLiteral("decreaseOnChars"), out.indent.decreaseOnChars);
        readIndArr(QStringLiteral("decreaseOnKeywords"), out.indent.decreaseOnKeywords);
        readIndArr(QStringLiteral("dedentAfterKeywords"), out.indent.dedentAfterKeywords);
        out.indent.autoClose = ind.value(QStringLiteral("autoClose")).toBool(out.indent.autoClose);
    }

    for (const QJsonValue &v : obj.value(QStringLiteral("run")).toArray()) {
        const QJsonObject step = v.toObject();
        RunStepSpec rs;
        rs.program = step.value(QStringLiteral("program")).toString();
        rs.cwd = step.value(QStringLiteral("cwd")).toString(QStringLiteral("{fileDir}"));
        for (const QJsonValue &a : step.value(QStringLiteral("args")).toArray())
            rs.args << a.toString();
        if (!rs.program.isEmpty())
            out.runSteps.push_back(rs);
    }
    if (obj.contains(QStringLiteral("languageServer")) && obj.value(QStringLiteral("languageServer")).isObject()) {
        const QJsonObject ls = obj.value(QStringLiteral("languageServer")).toObject();
        out.languageServer.program = ls.value(QStringLiteral("program")).toString();
        out.languageServer.languageId = ls.value(QStringLiteral("languageId")).toString(out.id);
        for (const QJsonValue &a : ls.value(QStringLiteral("args")).toArray())
            out.languageServer.args << a.toString();
    }
    return true;
}

void LanguageRegistry::loadJsonDir(const QString &dirPath)
{
    if (dirPath.isEmpty())
        return;
    QDir dir(dirPath);
    if (!dir.exists())
        return;
    const QFileInfoList files = dir.entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QFileInfo &fi : files) {
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        LanguageProfile lp;
        if (!parseProfileJson(doc.object(), lp))
            continue;
        lp.sourceJsonPath = fi.absoluteFilePath();
        // Se sovrascrive un profilo integrato senza specificare regole di indentazione o commenti,
        // eredita i campi mancanti dal profilo integrato!
        bool replaced = false;
        for (LanguageProfile &existing : m_profiles) {
            if (existing.id == lp.id) {
                if (lp.lineComment.isEmpty())
                    lp.lineComment = existing.lineComment;
                if (lp.blockCommentStart.isEmpty()) {
                    lp.blockCommentStart = existing.blockCommentStart;
                    lp.blockCommentEnd = existing.blockCommentEnd;
                }
                if (lp.keywords.isEmpty())
                    lp.keywords = existing.keywords;
                if (lp.types.isEmpty())
                    lp.types = existing.types;
                if (!doc.object().contains(QStringLiteral("indent")))
                    lp.indent = existing.indent;
                if (lp.filenamePatterns.isEmpty())
                    lp.filenamePatterns = existing.filenamePatterns;
                if (lp.shebangNames.isEmpty())
                    lp.shebangNames = existing.shebangNames;
                if (lp.aliases.isEmpty())
                    lp.aliases = existing.aliases;
                existing = lp;
                replaced = true;
                break;
            }
        }
        if (!replaced)
            m_profiles.push_back(lp);
    }
}

void LanguageRegistry::reloadUserProfiles(const QString &extraDir)
{
    {
        QMutexLocker lk(&m_profilesMutex);
        m_profiles = m_builtins;
        loadJsonDir(userProfilesDir());
        if (!extraDir.isEmpty())
            loadJsonDir(extraDir);
        m_profilesSnapshot = std::make_shared<const QVector<LanguageProfile>>(m_profiles);
    }
    emit profilesChanged();
}

std::shared_ptr<const QVector<LanguageProfile>> LanguageRegistry::snapshotProfiles() const
{
    QMutexLocker lk(&m_profilesMutex);
    return m_profilesSnapshot;
}

const LanguageProfile *LanguageRegistry::findInSnapshot(const QVector<LanguageProfile> &profiles, const QString &id)
{
    for (const LanguageProfile &p : profiles)
        if (p.id == id)
            return &p;
    return nullptr;
}

const LanguageProfile *LanguageRegistry::findById(const QString &id) const
{
    for (const LanguageProfile &p : m_profiles)
        if (p.id == id)
            return &p;
    return nullptr;
}

const LanguageProfile *LanguageRegistry::detectForFile(const QString &filePath) const
{
    const QString id = LanguageDetector::detectForFile(filePath);
    if (const LanguageProfile *p = findById(id))
        return p;
    return findById(QStringLiteral("text"));
}

QStringList LanguageRegistry::recentLanguageIds() const
{
    QStringList out;
    for (const QString &id : m_recent) {
        if (findById(id) && !out.contains(id))
            out << id;
        if (out.size() == 4)
            break;
    }
    return out;
}

void LanguageRegistry::recordUsed(const QString &id)
{
    if (!findById(id) || id == QLatin1String("text"))
        return;
    m_recent.removeAll(id);
    m_recent.prepend(id);
    while (m_recent.size() > 8)
        m_recent.removeLast();
    QSettings s;
    s.setValue(QStringLiteral("languages/recent"), m_recent);
}

QString LanguageRegistry::configuredTool(const QString &langId, const QString &role) const
{
    QSettings s;
    return s.value(QStringLiteral("tools/%1/%2").arg(langId, role)).toString().trimmed();
}

void LanguageRegistry::setConfiguredTool(const QString &langId, const QString &role, const QString &exePath)
{
    QSettings s;
    const QString key = QStringLiteral("tools/%1/%2").arg(langId, role);
    if (exePath.trimmed().isEmpty())
        s.remove(key);
    else
        s.setValue(key, exePath.trimmed());
    m_exeCache.clear();
    emit toolsChanged();
}

QString LanguageRegistry::resolveExecutable(const QString &langId, const QString &role, const QString &defaultProgram) const
{
    const QString cacheKey = langId + '|' + role + '|' + defaultProgram;
    auto it = m_exeCache.constFind(cacheKey);
    if (it != m_exeCache.constEnd())
        return *it;

    QString result;
    const QString custom = configuredTool(langId, role);
    if (!custom.isEmpty()) {
        if (QFileInfo(custom).isExecutable())
            result = custom;
        else
            result = QStandardPaths::findExecutable(custom);
    } else if (!defaultProgram.isEmpty()) {
        if (QFileInfo::exists(defaultProgram) && QFileInfo(defaultProgram).isExecutable())
            result = defaultProgram;
        else
            result = QStandardPaths::findExecutable(defaultProgram);
    }
    if (m_exeCache.size() >= 256)
        m_exeCache.clear();
    m_exeCache.insert(cacheKey, result);
    return result;
}

ToolStatus LanguageRegistry::checkToolStatus(const QString &langId) const
{
    ToolStatus st;
    const LanguageProfile *p = findById(langId);
    if (!p)
        return st;

    QString buildProg;
    QString buildLabel;
    if (p->isLatex) {
        buildProg = QStringLiteral("pdflatex");
        buildLabel = QStringLiteral("pdfLaTeX");
    } else if (!p->runSteps.isEmpty()) {
        buildProg = p->runSteps.first().program;
        buildLabel = buildProg;
        if (p->id == QLatin1String("c"))
            buildLabel = QStringLiteral("GCC / cc");
        else if (p->id == QLatin1String("cpp"))
            buildLabel = QStringLiteral("G++ / c++");
    }
    if (!buildProg.isEmpty() && !buildProg.startsWith('{')) {
        st.buildExecutable = resolveExecutable(p->id, QStringLiteral("compiler"), buildProg);
        st.buildAvailable = !st.buildExecutable.isEmpty();
    }

    if (!p->languageServer.program.isEmpty()) {
        st.lspExecutable = resolveExecutable(p->id, QStringLiteral("lsp"), p->languageServer.program);
        if (st.lspExecutable.isEmpty() && p->id == QLatin1String("python"))
            st.lspExecutable = resolveExecutable(p->id, QStringLiteral("lsp_alt"), QStringLiteral("basedpyright-langserver"));
        st.lspAvailable = !st.lspExecutable.isEmpty();
    }

    if (!st.buildAvailable && !st.lspAvailable && !p->languageServer.program.isEmpty()) {
        st.summaryMessage = QStringLiteral("Mancano %1 e %2. Puoi comunque modificare il file o configurare i percorsi.")
                                .arg(buildProg, p->languageServer.program);
    } else if (!st.buildAvailable) {
        st.summaryMessage = QStringLiteral("Manca %1. Configura un eseguibile già installato per eseguire con F5.").arg(buildProg);
    } else if (!st.lspAvailable && !p->languageServer.program.isEmpty()) {
        if (p->isLatex) {
            st.summaryMessage = QStringLiteral("Manca %1. Puoi comunque compilare e usare i completamenti locali.")
                                    .arg(p->languageServer.program);
        } else {
            st.summaryMessage = QStringLiteral("Manca %1. Puoi comunque compilare/eseguire con %2.")
                                    .arg(p->languageServer.program, buildLabel);
        }
    }
    return st;
}

QString LanguageRegistry::substituteVar(const QString &tpl, const QHash<QString, QString> &vars)
{
    QString out = tpl;
    for (auto it = vars.cbegin(); it != vars.cend(); ++it)
        out.replace('{' + it.key() + '}', it.value());
    return out;
}

QStringList LanguageRegistry::substituteArgs(const QStringList &args, const QHash<QString, QString> &vars)
{
    QStringList out;
    out.reserve(args.size());
    for (const QString &a : args)
        out << substituteVar(a, vars);
    return out;
}
