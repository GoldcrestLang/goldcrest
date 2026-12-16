#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <string_view>
#include <utility>

#include "goldcrest_common.h"
#include "goldcrest_compiler.h"
#include "goldcrest_format.h"
#include "goldcrest_hints.h"
#include "goldcrest_vm.h"

#if GOLDCREST_DEBUG_DUMP_COMPILED_CODE
  #include "goldcrest_debug.h"
#endif

// This is written in bottom-up order, so the tokenization comes first, then
// parsing/code generation. This minimizes the number of explicit forward
// declarations needed.

// The maximum number of local (i.e. not module level) variables that can be
// declared in a single function, method, or chunk of top level code. This is
// the maximum number of variables in scope at one time, and spans block scopes.
//
// Note that this limitation is also explicit in the bytecode. Since
// `CODE_LOAD_LOCAL` and `CODE_STORE_LOCAL` use a single argument byte to
// identify the local, only 256 can be in scope at one time.
static constexpr int MAX_LOCALS = 256;

// The maximum number of upvalues (i.e. variables from enclosing functions)
// that a function can close over.
static constexpr int MAX_UPVALUES = 256;

// The maximum number of distinct constants that a function can contain. This
// value is explicit in the bytecode since `CODE_CONSTANT` only takes a single
// two-byte argument.
static constexpr int MAX_CONSTANTS = 1 << 16;

// The maximum distance a CODE_JUMP or CODE_JUMP_IF instruction can move the
// instruction pointer.
static constexpr int MAX_JUMP = 1 << 16;

// The maximum depth that interpolation can nest. For example, this string has
// three levels:
//
//      "outside %(one + "%(two + "%(three)")")"
static constexpr int MAX_INTERPOLATION_NESTING = 8;

// The maximum depth that expressions, statements and functions can nest. The
// compiler recurses into each of them, and code that nests without end must not
// use up the stack of the host.
static constexpr int MAX_NESTING = 512;

// How many levels of [MAX_NESTING] a function takes. A [Compiler] is large, and
// each function that is being compiled has one on the stack.
static constexpr int FUNCTION_NESTING = 16;

// The buffer size used to format a compile error message, excluding the header
// with the module name and error location. A longer message is cut.
static constexpr size_t ERROR_MESSAGE_SIZE = 512;

enum class TokenType
{
  LeftParen,
  RightParen,
  LeftBracket,
  RightBracket,
  LeftBrace,
  RightBrace,
  Colon,
  Dot,
  DotDot,
  DotDotDot,
  Comma,
  Star,
  Slash,
  Percent,
  Hash,
  Plus,
  Minus,
  LtLt,
  GtGt,
  Pipe,
  PipePipe,
  Caret,
  Amp,
  AmpAmp,
  Bang,
  Tilde,
  Question,
  Eq,
  Lt,
  Gt,
  LtEq,
  GtEq,
  EqEq,
  BangEq,

  // An infix operator with a "=" after it, like "+=".
  OperatorEq,

  Break,
  Continue,
  Class,
  Construct,
  Else,
  False,
  For,
  Foreign,
  If,
  Import,
  As,
  In,
  Is,
  Null,
  Return,
  Static,
  Super,
  This,
  True,
  Var,
  While,

  Field,
  StaticField,
  Name,
  Number,

  // A string literal without any interpolation, or the last section of a
  // string following the last interpolated expression.
  String,

  // A portion of a string literal preceding an interpolated expression. This
  // string:
  //
  //     "a %(b) c %(d) e"
  //
  // is tokenized to:
  //
  //     Interpolation "a "
  //     Name          b
  //     Interpolation " c "
  //     Name          d
  //     String        " e"
  Interpolation,

  Line,

  Error,
  Eof
};

struct Token
{
  TokenType type = TokenType::Error;

  // The text of the token: a part of the source.
  std::string_view text;

  // The 1-based line where the token appears.
  int line = 0;

  // The parsed value if the token is a literal.
  Value value = UNDEFINED_VAL;

  // For [TokenType::Interpolation], the format of the expression that follows: a
  // part of the source, empty if there is none.
  std::string_view format = {};
};

// A module variable, and the local variable its name may be a misspelling of.
// That points into the source code.
struct NearLocal
{
  int symbol;
  std::string_view name;
};

struct Parser
{
  GoldcrestVM* vm;

  // The module being parsed.
  ObjModule* module;

  // The source code being parsed.
  const char* source;

  // The beginning of the currently-being-lexed token in [source].
  const char* tokenStart;

  // The current character being lexed in [source].
  const char* currentChar;

  // The 1-based line number of [currentChar].
  int currentLine = 1;

  // The upcoming token.
  Token next;

  // The most recently lexed token.
  Token current;

  // The most recently consumed/advanced token.
  Token previous;

  // Tracks the lexing state when tokenizing interpolated strings.
  //
  // Interpolated strings make the lexer not strictly regular: we don't know
  // whether a ")" should be treated as a RIGHT_PAREN token or as ending an
  // interpolated expression unless we know whether we are inside a string
  // interpolation and how many unmatched "(" there are. This is particularly
  // complex because interpolation can nest:
  //
  //     " %( " %( inner ) " ) "
  //
  // This tracks that state. The parser maintains a stack of ints, one for each
  // level of current interpolation nesting. Each value is the number of
  // unmatched "(" that are waiting to be closed.
  int parens[MAX_INTERPOLATION_NESTING];
  int numParens = 0;

  // The local variables near in name to a module variable used before there was
  // one, for the error if there never is.
  Buffer<NearLocal> nearLocals;

  // Whether compile errors should be printed to stderr or discarded.
  bool printErrors;

  // If a syntax or compile error has occurred.
  bool hasError = false;

  // How many levels of [MAX_NESTING] are in use.
  int nesting = 0;

  // Whether the rest of the source is skipped. What is missing in it is not an
  // error of its own then.
  bool isAbandoned = false;

  Parser(GoldcrestVM* vm, ObjModule* module, const char* source, bool printErrors)
    : vm(vm), module(module), source(source), tokenStart(source),
      currentChar(source), nearLocals(vm), printErrors(printErrors) {}
};

struct Local
{
  // The name of the local variable. This points directly into the original
  // source code string.
  std::string_view name;

  // The depth in the scope chain that this variable was declared at. Zero is
  // the outermost scope--parameters for a method, or the first local block in
  // top level code. One is the scope within that, etc.
  int depth;

  // If this local variable is being used as an upvalue.
  bool isUpvalue;
};

struct CompilerUpvalue
{
  // True if this upvalue is capturing a local variable from the enclosing
  // function. False if it's capturing an upvalue.
  bool isLocal;

  // The index of the local or upvalue being captured in the enclosing function.
  int index;
};

// Bookkeeping information for the current loop being compiled.
struct Loop
{
  // Index of the instruction that the loop should jump back to.
  int start;

  // Index of the argument for the CODE_JUMP_IF instruction used to exit the
  // loop. Stored so we can patch it once we know where the loop ends.
  int exitJump;

  // Index of the first instruction of the body of the loop.
  int body;

  // Depth of the scope(s) that need to be exited if a break is hit inside the
  // loop.
  int scopeDepth;

  // The loop enclosing this one, or nullptr if this is the outermost loop.
  Loop* enclosing;
};

// The different signature syntaxes for different kinds of methods.
enum class SignatureType
{
  // A name followed by a (possibly empty) parenthesized parameter list. Also
  // used for binary operators.
  Method,

  // Just a name. Also used for unary operators.
  Getter,

  // A name followed by "=".
  Setter,

  // A square bracketed parameter list.
  Subscript,

  // A square bracketed parameter list followed by "=".
  SubscriptSetter,

  // A constructor initializer function. This has a distinct signature to
  // prevent it from being invoked directly outside of the constructor on the
  // metaclass.
  Initializer
};

struct Signature
{
  std::string_view name;
  SignatureType type;
  int arity = 0;
};

// Bookkeeping information for compiling a class definition.
struct ClassInfo
{
  // The name of the class.
  ObjString* name;

  // Attributes for the class itself
  ObjMap* classAttributes = nullptr;
  // Attributes for methods in this class
  ObjMap* methodAttributes = nullptr;

  // Symbol table for the fields of the class.
  SymbolTable fields;

  // Symbols for the methods defined by the class. Used to detect duplicate
  // method definitions.
  IntBuffer methods;
  IntBuffer staticMethods;

  // True if the class being compiled is a foreign class.
  bool isForeign;

  // True if the current method being compiled is static.
  bool inStatic = false;

  // The signature of the method being compiled.
  Signature* signature = nullptr;

  ClassInfo(GoldcrestVM* vm, ObjString* name, bool isForeign)
    : name(name), fields(vm), methods(vm), staticMethods(vm),
      isForeign(isForeign) {}
};

struct Compiler
{
  Parser* parser;

  // The compiler for the function enclosing this one, or nullptr if it's the
  // top level.
  Compiler* parent;

  // The currently in scope local variables.
  Local locals[MAX_LOCALS];

  // The number of local variables currently in scope.
  int numLocals = 1;

  // The upvalues that this function has captured from outer scopes. The count
  // of them is stored in [numUpvalues].
  CompilerUpvalue upvalues[MAX_UPVALUES];

  // The current level of block scope nesting, where zero is no nesting. A -1
  // here means top-level code is being compiled and there is no block scope
  // in effect at all. Any variables declared will be module-level.
  int scopeDepth;

  // The current number of slots (locals and temporaries) in use.
  //
  // We use this and maxSlots to track the maximum number of additional slots
  // a function may need while executing. When the function is called, the
  // fiber will check to ensure its stack has enough room to cover that worst
  // case and grow the stack if needed.
  //
  // This value here doesn't include parameters to the function. Since those
  // are already pushed onto the stack by the caller and tracked there, we
  // don't need to double count them here.
  int numSlots = 1;

  // The current innermost loop being compiled, or nullptr if not in a loop.
  Loop* loop = nullptr;

  // If this is a compiler for a method, keeps track of the class enclosing it.
  ClassInfo* enclosingClass = nullptr;

  // The function being compiled.
  ObjFn* fn = nullptr;

  // The constants for the function being compiled.
  ObjMap* constants = nullptr;

  // Whether or not the compiler is for a constructor initializer
  bool isInitializer = false;

  // The number of attributes seen while parsing.
  // We track this separately as compile time attributes
  // are not stored, so we can't rely on attributes->count
  // to enforce an error message when attributes are used
  // anywhere other than methods or classes.
  int numAttributes = 0;
  // Attributes for the next class or method.
  ObjMap* attributes = nullptr;

  // Starts compiling a function inside the one of [parent]. As long as it
  // exists the VM knows about the compiler, and keeps what it uses alive.
  Compiler(Parser* parser, Compiler* parent, bool isMethod);
  ~Compiler();

  Compiler(const Compiler&) = delete;
  Compiler& operator=(const Compiler&) = delete;

  GoldcrestVM* vm() const { return parser->vm; }
};

// Describes where a variable is declared.
enum class Scope
{
  // A local variable in the current function.
  Local,

  // A local variable declared in an enclosing function.
  Upvalue,

  // A top-level module variable.
  Module
};

// A reference to a variable and the scope where it is defined. This contains
// enough information to emit correct code to load or store the variable.
struct Variable
{
  // The stack slot, upvalue slot, or module symbol defining the variable.
  int index;

  // Where the variable is declared.
  Scope scope;
};

// Forward declarations
static void disallowAttributes(Compiler* compiler);
static void addToAttributeGroup(Compiler* compiler, Value group, Value key, Value value);
static void emitClassAttributes(Compiler* compiler, ClassInfo* classInfo);
static void copyAttributes(Compiler* compiler, ObjMap* into);
static void copyMethodAttributes(Compiler* compiler, bool isForeign,
                                 bool isStatic, std::string_view fullSignature);

// The stack effect of each opcode. The index in the array is the opcode, and
// the value is the stack effect of that instruction.
static const int stackEffects[] = {
  #define OPCODE(_, effect) effect,
  #include "goldcrest_opcodes.h"
  #undef OPCODE
};

using ErrorText = FixedText<ERROR_MESSAGE_SIZE>;

static void printError(Parser* parser, int line, std::string_view label,
                       std::string_view message)
{
  parser->hasError = true;
  if (!parser->printErrors || parser->isAbandoned) return;

  // Only report errors if there is anyone to handle them.
  const auto& report = parser->vm->options.error;
  if (!report) return;

  const ObjString* module = parser->module->name;
  report({goldcrest::ErrorType::Compile,
          module != nullptr ? module->text() : "<unknown>", line,
          ErrorText("{}: {}", label, message).text()});
}

// Outputs a lexical error.
static void lexError(Parser* parser, std::string_view message)
{
  printError(parser, parser->currentLine, "Error", message);
}

template <typename First, typename... Args>
static void lexError(Parser* parser, std::format_string<First, Args...> format,
                     First&& first, Args&&... args)
{
  lexError(parser, ErrorText(format, std::forward<First>(first),
                             std::forward<Args>(args)...).text());
}

// Outputs a compile or syntax error. This also marks the compilation as having
// an error, which ensures that the resulting code will be discarded and never
// run. This means that after calling error(), it's fine to generate whatever
// invalid bytecode you want since it won't be used.
//
// You'll note that most places that call error() continue to parse and compile
// after that. That's so that we can try to find as many compilation errors in
// one pass as possible instead of just bailing at the first one.
static void error(Compiler* compiler, std::string_view message)
{
  Parser* parser = compiler->parser;
  const Token& token = parser->previous;

  // If the parse error was caused by an error token, the lexer has already
  // reported it.
  if (token.type == TokenType::Error) return;

  if (token.type == TokenType::Line)
  {
    printError(parser, token.line, "Error at newline", message);
  }
  else if (token.type == TokenType::Eof)
  {
    printError(parser, token.line, "Error at end of file", message);
  }
  else
  {
    bool isCut = token.text.size() > MAX_VARIABLE_NAME;
    ErrorText label("Error at '{}{}'", token.text.substr(0, MAX_VARIABLE_NAME),
                    isCut ? "..." : "");
    printError(parser, token.line, label.text(), message);
  }
}

template <typename First, typename... Args>
static void error(Compiler* compiler, std::format_string<First, Args...> format,
                  First&& first, Args&&... args)
{
  error(compiler, ErrorText(format, std::forward<First>(first),
                            std::forward<Args>(args)...).text());
}

// Takes [levels] of [MAX_NESTING] for as long as it exists. It converts to false
// if there are not that many left, after reporting that and moving the parser to
// the end of the source: all that is left is to return.
class Nesting
{
public:
  explicit Nesting(Compiler* compiler, int levels = 1)
    : parser_(compiler->parser), levels_(levels)
  {
    parser_->nesting += levels_;
    if (isAllowed() || parser_->isAbandoned) return;

    error(compiler, "Code is nested too deeply.");
    parser_->isAbandoned = true;
    parser_->next.type = TokenType::Eof;
    parser_->current = parser_->next;
  }

  ~Nesting() { parser_->nesting -= levels_; }

  Nesting(const Nesting&) = delete;
  Nesting& operator=(const Nesting&) = delete;

  explicit operator bool() const { return isAllowed(); }

private:
  bool isAllowed() const { return parser_->nesting <= MAX_NESTING; }

  Parser* parser_;
  int levels_;
};

// Adds [constant] to the constant pool and returns its index.
static int addConstant(Compiler* compiler, Value constant)
{
  if (compiler->parser->hasError) return -1;

  // See if we already have a constant for the value. If so, reuse it.
  if (compiler->constants != nullptr)
  {
    Value existing = compiler->constants->get(constant);
    if (existing.isNum()) return (int)existing.asNum();
  }

  // It's a new constant.
  if (compiler->fn->constants.count < MAX_CONSTANTS)
  {
    {
      Root constantRoot(compiler->vm(), constant);
      compiler->fn->constants.write(constant);
    }

    if (compiler->constants == nullptr)
    {
      compiler->constants = ObjMap::create(compiler->vm());
    }
    compiler->constants->set(constant, Value(compiler->fn->constants.count - 1));
  }
  else
  {
    error(compiler, "A function may only contain {} unique constants.",
          MAX_CONSTANTS);
  }

  return compiler->fn->constants.count - 1;
}

Compiler::Compiler(Parser* parser, Compiler* parent, bool isMethod)
  : parser(parser), parent(parent),
    // At the top level there is no block scope in effect. A nested function or
    // method has its own scope for parameters.
    scopeDepth(parent == nullptr ? -1 : 0)
{
  // Declare a local slot for either the closure or method receiver so that we
  // don't try to reuse that slot for a user-defined local variable. For
  // methods, we name it "this", so that we can resolve references to that like
  // a normal variable. For functions, they have no explicit "this", so we use
  // an empty name. That way references to "this" inside a function walks up
  // the parent chain to find a method enclosing the function whose "this" we
  // can close over.
  locals[0] = {isMethod ? "this" : "", -1, false};

  parser->vm->compiler = this;
  attributes = ObjMap::create(parser->vm);
  fn = ObjFn::create(parser->vm, parser->module, numLocals);
}

Compiler::~Compiler() { parser->vm->compiler = parent; }

// Lexing ----------------------------------------------------------------------

struct Keyword
{
  std::string_view identifier;
  TokenType tokenType;
};

static constexpr Keyword keywords[] =
{
  {"break",     TokenType::Break},
  {"continue",  TokenType::Continue},
  {"class",     TokenType::Class},
  {"construct", TokenType::Construct},
  {"else",      TokenType::Else},
  {"false",     TokenType::False},
  {"for",       TokenType::For},
  {"foreign",   TokenType::Foreign},
  {"if",        TokenType::If},
  {"import",    TokenType::Import},
  {"as",        TokenType::As},
  {"in",        TokenType::In},
  {"is",        TokenType::Is},
  {"null",      TokenType::Null},
  {"return",    TokenType::Return},
  {"static",    TokenType::Static},
  {"super",     TokenType::Super},
  {"this",      TokenType::This},
  {"true",      TokenType::True},
  {"var",       TokenType::Var},
  {"while",     TokenType::While},
};

// Returns true if [c] is a valid (non-initial) identifier character.
static bool isName(char c)
{
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// Returns true if [c] is a digit.
static bool isDigit(char c)
{
  return c >= '0' && c <= '9';
}

// Returns the current character the parser is sitting on.
static char peekChar(Parser* parser)
{
  return *parser->currentChar;
}

// Returns the character after the current character.
static char peekNextChar(Parser* parser)
{
  // If we're at the end of the source, don't read past it.
  if (peekChar(parser) == '\0') return '\0';
  return *(parser->currentChar + 1);
}

// Advances the parser forward one character, but never past the end of the
// source: there it returns '\0' and stays.
static char nextChar(Parser* parser)
{
  char c = peekChar(parser);
  if (c == '\0') return c;

  parser->currentChar++;
  if (c == '\n') parser->currentLine++;
  return c;
}

// If the current character is [c], consumes it and returns `true`.
static bool matchChar(Parser* parser, char c)
{
  if (peekChar(parser) != c) return false;
  nextChar(parser);
  return true;
}

// Sets the parser's current token to the given [type] and current character
// range.
static void makeToken(Parser* parser, TokenType type)
{
  parser->next.type = type;
  parser->next.text = {parser->tokenStart, parser->currentChar};
  parser->next.line = parser->currentLine;

  // Make line tokens appear on the line containing the "\n".
  if (type == TokenType::Line) parser->next.line--;
}

// If the current character is [c], then consumes it and makes a token of type
// [two]. Otherwise makes a token of type [one].
static void twoCharToken(Parser* parser, char c, TokenType two, TokenType one)
{
  makeToken(parser, matchChar(parser, c) ? two : one);
}

// Makes a token of the infix operator [type], or of its assignment if the next
// character is "=".
static void operatorToken(Parser* parser, TokenType type)
{
  makeToken(parser, matchChar(parser, '=') ? TokenType::OperatorEq : type);
}

// Skips the rest of the current line.
static void skipLineComment(Parser* parser)
{
  while (peekChar(parser) != '\n' && peekChar(parser) != '\0')
  {
    nextChar(parser);
  }
}

// Skips the rest of a block comment.
static void skipBlockComment(Parser* parser)
{
  int nesting = 1;
  while (nesting > 0)
  {
    if (peekChar(parser) == '\0')
    {
      lexError(parser, "Unterminated block comment.");
      return;
    }

    if (peekChar(parser) == '/' && peekNextChar(parser) == '*')
    {
      nextChar(parser);
      nextChar(parser);
      nesting++;
      continue;
    }

    if (peekChar(parser) == '*' && peekNextChar(parser) == '/')
    {
      nextChar(parser);
      nextChar(parser);
      nesting--;
      continue;
    }

    // Regular comment character.
    nextChar(parser);
  }
}

// Reads the next character, which should be a hex digit (0-9, a-f, or A-F) and
// returns its numeric value. If the character isn't a hex digit, returns -1.
static int readHexDigit(Parser* parser)
{
  char c = peekChar(parser);
  int digit = c >= '0' && c <= '9' ? c - '0'
            : c >= 'a' && c <= 'f' ? c - 'a' + 10
            : c >= 'A' && c <= 'F' ? c - 'A' + 10
            : -1;

  // Don't consume it if it isn't expected.
  if (digit != -1) nextChar(parser);
  return digit;
}

// Parses the numeric value of the current token.
static void makeNumber(Parser* parser, bool isHex)
{
  errno = 0;

  if (isHex)
  {
    parser->next.value = Value(std::strtoll(parser->tokenStart, nullptr, 16));
  }
  else
  {
    parser->next.value = Value(std::strtod(parser->tokenStart, nullptr));
  }

  if (errno == ERANGE)
  {
    lexError(parser, "Number literal was too large.");
    parser->next.value = Value(0);
  }

  // We don't check that the entire token is consumed after calling strtoll()
  // or strtod() because we've already scanned it ourselves and know it's valid.

  makeToken(parser, TokenType::Number);
}

// Finishes lexing a hexadecimal number literal.
static void readHexNumber(Parser* parser)
{
  // Skip past the `x` used to denote a hexadecimal literal.
  nextChar(parser);

  // Iterate over all the valid hexadecimal digits found.
  while (readHexDigit(parser) != -1) continue;

  makeNumber(parser, true);
}

// Finishes lexing a number literal.
static void readNumber(Parser* parser)
{
  while (isDigit(peekChar(parser))) nextChar(parser);

  // See if it has a floating point. Make sure there is a digit after the "."
  // so we don't get confused by method calls on number literals.
  if (peekChar(parser) == '.' && isDigit(peekNextChar(parser)))
  {
    nextChar(parser);
    while (isDigit(peekChar(parser))) nextChar(parser);
  }

  // See if the number is in scientific notation.
  if (matchChar(parser, 'e') || matchChar(parser, 'E'))
  {
    // Allow a single positive/negative exponent symbol.
    if(!matchChar(parser, '+'))
    {
      matchChar(parser, '-');
    }

    if (!isDigit(peekChar(parser)))
    {
      lexError(parser, "Unterminated scientific notation.");
    }

    while (isDigit(peekChar(parser))) nextChar(parser);
  }

  makeNumber(parser, false);
}

// Finishes lexing an identifier. Handles reserved words.
static void readName(Parser* parser, TokenType type)
{
  while (isName(peekChar(parser)) || isDigit(peekChar(parser)))
  {
    nextChar(parser);
  }

  std::string_view name(parser->tokenStart, parser->currentChar);

  // Update the type if it's a keyword.
  auto keyword = std::ranges::find(keywords, name, &Keyword::identifier);
  if (keyword != std::end(keywords)) type = keyword->tokenType;

  parser->next.value = Value(ObjString::create(parser->vm, name));
  makeToken(parser, type);
}

// Reads [digits] hex digits in a string literal and returns their number value.
static uint32_t readHexEscape(Parser* parser, int digits, const char* description)
{
  uint32_t value = 0;
  for (int i = 0; i < digits; i++)
  {
    if (peekChar(parser) == '"' || peekChar(parser) == '\0')
    {
      lexError(parser, "Incomplete {} escape sequence.", description);
      break;
    }

    int digit = readHexDigit(parser);
    if (digit == -1)
    {
      lexError(parser, "Invalid {} escape sequence.", description);
      break;
    }

    value = (value * 16) | digit;
  }

  return value;
}

// Reads a hex digit Unicode escape sequence in a string literal.
static void readUnicodeEscape(Parser* parser, ByteBuffer* string, int length)
{
  const uint32_t value = readHexEscape(parser, length, "Unicode");
  if (value > 0x10ffff)
  {
    lexError(parser, "There is no code point after U+10FFFF.");
    return;
  }

  // Grow the buffer enough for the encoded result.
  int numBytes = utf8::encodedSize(value);
  string->fill(0, numBytes);
  utf8::encode(value, string->data + string->count - numBytes);
}

// The bytes of [string] as text.
static std::string_view textOf(const ByteBuffer& string)
{
  return {reinterpret_cast<const char*>(string.data),
          static_cast<size_t>(string.count)};
}

static void readRawString(Parser* parser)
{
  ByteBuffer string(parser->vm);

  //consume the second and third "
  nextChar(parser);
  nextChar(parser);

  int skipStart = 0;
  int firstNewline = -1;

  int skipEnd = -1;
  int lastNewline = -1;

  for (;;)
  {
    char c = nextChar(parser);
    char c1 = peekChar(parser);
    char c2 = peekNextChar(parser);

    if (c == '\r') continue;

    if (c == '\n') {
      lastNewline = string.count;
      skipEnd = lastNewline;
      firstNewline = firstNewline == -1 ? string.count : firstNewline;
    }

    if (c == '"' && c1 == '"' && c2 == '"') break;

    bool isWhitespace = c == ' ' || c == '\t';
    skipEnd = c == '\n' || isWhitespace ? skipEnd : -1;

    // If we haven't seen a newline or other character yet,
    // and still seeing whitespace, count the characters
    // as skippable till we know otherwise
    bool skippable = skipStart != -1 && isWhitespace && firstNewline == -1;
    skipStart = skippable ? string.count + 1 : skipStart;

    // We've counted leading whitespace till we hit something else,
    // but it's not a newline, so we reset skipStart since we need these characters
    if (firstNewline == -1 && !isWhitespace && c != '\n') skipStart = -1;

    if (c == '\0' || c1 == '\0' || c2 == '\0')
    {
      lexError(parser, "Unterminated raw string.");
      break;
    }

    string.write(c);
  }

  //consume the second and third "
  nextChar(parser);
  nextChar(parser);

  int offset = 0;
  int count = string.count;

  if(firstNewline != -1 && skipStart == firstNewline) offset = firstNewline + 1;
  if(lastNewline != -1 && skipEnd == lastNewline) count = lastNewline;

  // Not terminated, there may be nothing after that first newline.
  offset = std::min(offset, string.count);
  count -= (offset > count) ? count : offset;

  parser->next.value = Value(ObjString::create(
      parser->vm, textOf(string).substr(offset, count)));
  makeToken(parser, TokenType::String);
}

// Reads the format after the "%" of an interpolation, if there is one.
static std::string_view readFormat(Parser* parser)
{
  const char* const start = parser->currentChar;
  const char* end = start;
  while (Format::isPart(*end)) end++;

  // What is not followed by "(" is no interpolation, whatever it is.
  if (*end != '(') return {};

  const std::string_view format(start, end);
  if (!Format::parse(format)) lexError(parser, "Invalid format '{}'.", format);
  parser->currentChar = end;
  return format;
}

// Finishes lexing a string literal.
static void readString(Parser* parser)
{
  ByteBuffer string(parser->vm);
  TokenType type = TokenType::String;
  std::string_view format;

  for (;;)
  {
    char c = nextChar(parser);
    if (c == '"') break;
    if (c == '\r') continue;

    if (c == '\0')
    {
      lexError(parser, "Unterminated string.");
      break;
    }

    if (c == '%')
    {
      if (parser->numParens < MAX_INTERPOLATION_NESTING)
      {
        format = readFormat(parser);
        if (nextChar(parser) != '(') lexError(parser, "Expect '(' after '%'.");

        parser->parens[parser->numParens++] = 1;
        type = TokenType::Interpolation;
        break;
      }

      lexError(parser, "Interpolation may only nest {} levels deep.",
               MAX_INTERPOLATION_NESTING);
    }

    if (c == '\\')
    {
      switch (nextChar(parser))
      {
        case '"':  string.write('"'); break;
        case '\\': string.write('\\'); break;
        case '%':  string.write('%'); break;
        case '0':  string.write('\0'); break;
        case 'a':  string.write('\a'); break;
        case 'b':  string.write('\b'); break;
        case 'e':  string.write('\33'); break;
        case 'f':  string.write('\f'); break;
        case 'n':  string.write('\n'); break;
        case 'r':  string.write('\r'); break;
        case 't':  string.write('\t'); break;
        case 'u':  readUnicodeEscape(parser, &string, 4); break;
        case 'U':  readUnicodeEscape(parser, &string, 8); break;
        case 'v':  string.write('\v'); break;
        case 'x':
          string.write(readHexEscape(parser, 2, "byte"));
          break;

        // The end of the source: the string is found unterminated next.
        case '\0': break;

        default:
          lexError(parser, "Invalid escape character '{}'.",
                   *(parser->currentChar - 1));
          break;
      }
    }
    else
    {
      string.write(c);
    }
  }

  parser->next.value = Value(ObjString::create(parser->vm, textOf(string)));
  parser->next.format = format;
  makeToken(parser, type);
}

// Lex the next token and store it in [parser.next].
static void nextToken(Parser* parser)
{
  parser->previous = parser->current;
  parser->current = parser->next;

  // If we are out of tokens, don't try to tokenize any more. We *do* still
  // copy the TokenType::Eof to previous so that code that expects it to be
  // consumed will still work.
  if (parser->next.type == TokenType::Eof) return;
  if (parser->current.type == TokenType::Eof) return;

  while (peekChar(parser) != '\0')
  {
    parser->tokenStart = parser->currentChar;

    char c = nextChar(parser);
    switch (c)
    {
      case '(':
        // If we are inside an interpolated expression, count the unmatched "(".
        if (parser->numParens > 0) parser->parens[parser->numParens - 1]++;
        makeToken(parser, TokenType::LeftParen);
        return;

      case ')':
        // If we are inside an interpolated expression, count the ")".
        if (parser->numParens > 0 &&
            --parser->parens[parser->numParens - 1] == 0)
        {
          // This is the final ")", so the interpolation expression has ended.
          // This ")" now begins the next section of the template string.
          parser->numParens--;
          readString(parser);
          return;
        }

        makeToken(parser, TokenType::RightParen);
        return;

      case '[': makeToken(parser, TokenType::LeftBracket); return;
      case ']': makeToken(parser, TokenType::RightBracket); return;
      case '{': makeToken(parser, TokenType::LeftBrace); return;
      case '}': makeToken(parser, TokenType::RightBrace); return;
      case ':': makeToken(parser, TokenType::Colon); return;
      case ',': makeToken(parser, TokenType::Comma); return;
      case '*': operatorToken(parser, TokenType::Star); return;
      case '%': operatorToken(parser, TokenType::Percent); return;
      case '#': {
        // Ignore shebang on the first line.
        if (parser->currentLine == 1 && peekChar(parser) == '!' && peekNextChar(parser) == '/')
        {
          skipLineComment(parser);
          break;
        }
        // Otherwise we treat it as a token
        makeToken(parser, TokenType::Hash);
        return;
      }
      case '^': operatorToken(parser, TokenType::Caret); return;
      case '+': operatorToken(parser, TokenType::Plus); return;
      case '-': operatorToken(parser, TokenType::Minus); return;
      case '~': makeToken(parser, TokenType::Tilde); return;
      case '?': makeToken(parser, TokenType::Question); return;

      case '|':
        if (matchChar(parser, '|'))
        {
          makeToken(parser, TokenType::PipePipe);
        }
        else
        {
          operatorToken(parser, TokenType::Pipe);
        }
        return;

      case '&':
        if (matchChar(parser, '&'))
        {
          makeToken(parser, TokenType::AmpAmp);
        }
        else
        {
          operatorToken(parser, TokenType::Amp);
        }
        return;

      case '=': twoCharToken(parser, '=', TokenType::EqEq, TokenType::Eq); return;
      case '!': twoCharToken(parser, '=', TokenType::BangEq, TokenType::Bang); return;

      case '.':
        if (matchChar(parser, '.'))
        {
          twoCharToken(parser, '.', TokenType::DotDotDot, TokenType::DotDot);
          return;
        }

        makeToken(parser, TokenType::Dot);
        return;

      case '/':
        if (matchChar(parser, '/'))
        {
          skipLineComment(parser);
          break;
        }

        if (matchChar(parser, '*'))
        {
          skipBlockComment(parser);
          break;
        }

        operatorToken(parser, TokenType::Slash);
        return;

      case '<':
        if (matchChar(parser, '<'))
        {
          operatorToken(parser, TokenType::LtLt);
        }
        else
        {
          twoCharToken(parser, '=', TokenType::LtEq, TokenType::Lt);
        }
        return;

      case '>':
        if (matchChar(parser, '>'))
        {
          operatorToken(parser, TokenType::GtGt);
        }
        else
        {
          twoCharToken(parser, '=', TokenType::GtEq, TokenType::Gt);
        }
        return;

      case '\n':
        makeToken(parser, TokenType::Line);
        return;

      case ' ':
      case '\r':
      case '\t':
        // Skip forward until we run out of whitespace.
        while (peekChar(parser) == ' ' ||
               peekChar(parser) == '\r' ||
               peekChar(parser) == '\t')
        {
          nextChar(parser);
        }
        break;

      case '"': {
        if(peekChar(parser) == '"' && peekNextChar(parser)  == '"') {
          readRawString(parser);
          return;
        }
        readString(parser); return;
      }
      case '_':
        readName(parser,
                 peekChar(parser) == '_' ? TokenType::StaticField
                                         : TokenType::Field);
        return;

      case '0':
        if (peekChar(parser) == 'x')
        {
          readHexNumber(parser);
          return;
        }

        readNumber(parser);
        return;

      default:
        if (isName(c))
        {
          readName(parser, TokenType::Name);
        }
        else if (isDigit(c))
        {
          readNumber(parser);
        }
        else
        {
          if (c >= 32 && c <= 126)
          {
            lexError(parser, "Invalid character '{}'.", c);
          }
          else
          {
            // Don't show non-ASCII values since we didn't UTF-8 decode the
            // bytes. Since there are no non-ASCII byte values that are
            // meaningful code units in Goldcrest, the lexer works on raw bytes,
            // even though the source code and console output are UTF-8.
            lexError(parser, "Invalid byte 0x{:x}.", static_cast<uint8_t>(c));
          }
          parser->next.type = TokenType::Error;
          parser->next.text = {};
        }
        return;
    }
  }

  // If we get here, we're out of source, so just make EOF tokens.
  parser->tokenStart = parser->currentChar;
  makeToken(parser, TokenType::Eof);
}

// Parsing ---------------------------------------------------------------------

// Returns the type of the current token.
static TokenType peek(Compiler* compiler)
{
  return compiler->parser->current.type;
}

// Returns the type of the current token.
static TokenType peekNext(Compiler* compiler)
{
  return compiler->parser->next.type;
}

// Consumes the current token if its type is [expected]. Returns true if a
// token was consumed.
static bool match(Compiler* compiler, TokenType expected)
{
  if (peek(compiler) != expected) return false;

  nextToken(compiler->parser);
  return true;
}

// Consumes the current token. Emits an error if its type is not [expected].
static void consume(Compiler* compiler, TokenType expected,
                    std::string_view errorMessage)
{
  nextToken(compiler->parser);
  if (compiler->parser->previous.type != expected)
  {
    error(compiler, errorMessage);

    // If the next token is the one we want, assume the current one is just a
    // spurious error and discard it to minimize the number of cascaded errors.
    if (compiler->parser->current.type == expected) nextToken(compiler->parser);
  }
}

// Matches one or more newlines. Returns true if at least one was found.
static bool matchLine(Compiler* compiler)
{
  if (!match(compiler, TokenType::Line)) return false;

  while (match(compiler, TokenType::Line));
  return true;
}

// Discards any newlines starting at the current token.
static void ignoreNewlines(Compiler* compiler)
{
  matchLine(compiler);
}

// Consumes the current token. Emits an error if it is not a newline. Then
// discards any duplicate newlines following it.
static void consumeLine(Compiler* compiler, std::string_view errorMessage)
{
  consume(compiler, TokenType::Line, errorMessage);
  ignoreNewlines(compiler);
}

static void allowLineBeforeDot(Compiler* compiler) {
  if (peek(compiler) == TokenType::Line && peekNext(compiler) == TokenType::Dot) {
    nextToken(compiler->parser);
  }
}

// Variables and scopes --------------------------------------------------------

// Emits one single-byte argument. Returns its index.
static int emitByte(Compiler* compiler, int byte)
{
  compiler->fn->code.write(static_cast<uint8_t>(byte));

  // Assume the instruction is associated with the most recently consumed token.
  compiler->fn->debug->sourceLines.write(
      compiler->parser->previous.line);

  return compiler->fn->code.count - 1;
}

// Emits one bytecode instruction.
static void emitOp(Compiler* compiler, Code instruction)
{
  emitByte(compiler, instruction);

  // Keep track of the stack's high water mark.
  compiler->numSlots += stackEffects[instruction];
  if (compiler->numSlots > compiler->fn->maxSlots)
  {
    compiler->fn->maxSlots = compiler->numSlots;
  }
}

// Emits one 16-bit argument, which will be written big endian.
static void emitShort(Compiler* compiler, int arg)
{
  emitByte(compiler, (arg >> 8) & 0xff);
  emitByte(compiler, arg & 0xff);
}

// Emits one bytecode instruction followed by a 8-bit argument. Returns the
// index of the argument in the bytecode.
static int emitByteArg(Compiler* compiler, Code instruction, int arg)
{
  emitOp(compiler, instruction);
  return emitByte(compiler, arg);
}

// Emits one bytecode instruction followed by a 16-bit argument, which will be
// written big endian.
static void emitShortArg(Compiler* compiler, Code instruction, int arg)
{
  emitOp(compiler, instruction);
  emitShort(compiler, arg);
}

// Emits [instruction] followed by a placeholder for a jump offset. The
// placeholder can be patched by calling [jumpPatch]. Returns the index of the
// placeholder.
static int emitJump(Compiler* compiler, Code instruction)
{
  emitOp(compiler, instruction);
  emitByte(compiler, 0xff);
  return emitByte(compiler, 0xff) - 1;
}

// Creates a new constant for the current value and emits the bytecode to load
// it from the constant table.
static void emitConstant(Compiler* compiler, Value value)
{
  int constant = addConstant(compiler, value);

  // Compile the code to load the constant.
  emitShortArg(compiler, CODE_CONSTANT, constant);
}

// Create a new local variable with [name]. Assumes the current scope is local
// and the name is unique.
static int addLocal(Compiler* compiler, std::string_view name)
{
  compiler->locals[compiler->numLocals] = {name, compiler->scopeDepth, false};
  return compiler->numLocals++;
}

// Declares a variable in the current scope whose name is the given token.
//
// If [token] is `nullptr`, uses the previously consumed token. Returns its symbol.
static int declareVariable(Compiler* compiler, const Token* token)
{
  if (token == nullptr) token = &compiler->parser->previous;

  if (token->text.size() > MAX_VARIABLE_NAME)
  {
    error(compiler, "Variable name cannot be longer than {} characters.",
          MAX_VARIABLE_NAME);
  }

  // Top-level module scope.
  if (compiler->scopeDepth == -1)
  {
    int line = -1;
    int symbol = compiler->parser->module->define(token->text, NULL_VAL, &line);

    if (symbol == -1)
    {
      error(compiler, "Module variable is already defined.");
    }
    else if (symbol == -2)
    {
      error(compiler, "Too many module variables defined.");
    }
    else if (symbol == -3)
    {
      error(compiler,
        "Variable '{}' referenced before this definition (first use at line {}).",
        token->text, line);
    }

    return symbol;
  }

  // See if there is already a variable with this name declared in the current
  // scope. (Outer scopes are OK: those get shadowed.)
  for (int i = compiler->numLocals - 1; i >= 0; i--)
  {
    Local* local = &compiler->locals[i];

    // Once we escape this scope and hit an outer one, we can stop.
    if (local->depth < compiler->scopeDepth) break;

    if (local->name == token->text)
    {
      error(compiler, "Variable is already declared in this scope.");
      return i;
    }
  }

  if (compiler->numLocals == MAX_LOCALS)
  {
    error(compiler, "Cannot declare more than {} variables in one scope.",
          MAX_LOCALS);
    return -1;
  }

  return addLocal(compiler, token->text);
}

// Parses a name token and declares a variable in the current scope with that
// name. Returns its slot.
static int declareNamedVariable(Compiler* compiler)
{
  consume(compiler, TokenType::Name, "Expect variable name.");
  return declareVariable(compiler, nullptr);
}

// Stores a variable with the previously defined symbol in the current scope.
static void defineVariable(Compiler* compiler, int symbol)
{
  // Store the variable. If it's a local, the result of the initializer is
  // in the correct slot on the stack already so we're done.
  if (compiler->scopeDepth >= 0) return;

  // It's a module-level variable, so store the value in the module slot and
  // then discard the temporary for the initializer.
  emitShortArg(compiler, CODE_STORE_MODULE_VAR, symbol);
  emitOp(compiler, CODE_POP);
}

// Starts a new local block scope.
static void pushScope(Compiler* compiler)
{
  compiler->scopeDepth++;
}

// Generates code to discard local variables at [depth] or greater. Does *not*
// actually undeclare variables or pop any scopes, though. This is called
// directly when compiling "break" statements to ditch the local variables
// before jumping out of the loop even though they are still in scope *past*
// the break instruction.
//
// Returns the number of local variables that were eliminated.
static int discardLocals(Compiler* compiler, int depth)
{
  int local = compiler->numLocals - 1;
  while (local >= 0 && compiler->locals[local].depth >= depth)
  {
    // If the local was closed over, make sure the upvalue gets closed when it
    // goes out of scope on the stack. We use emitByte() and not emitOp() here
    // because we don't want to track that stack effect of these pops since the
    // variables are still in scope after the break.
    if (compiler->locals[local].isUpvalue)
    {
      emitByte(compiler, CODE_CLOSE_UPVALUE);
    }
    else
    {
      emitByte(compiler, CODE_POP);
    }

    local--;
  }

  return compiler->numLocals - local - 1;
}

// Closes the last pushed block scope and discards any local variables declared
// in that scope. This should only be called in a statement context where no
// temporaries are still on the stack.
static void popScope(Compiler* compiler)
{
  ASSERT(compiler->scopeDepth > -1, "Cannot exit top-level scope.");

  int popped = discardLocals(compiler, compiler->scopeDepth);
  compiler->numLocals -= popped;
  compiler->numSlots -= popped;
  compiler->scopeDepth--;
}

// Attempts to look up the name in the local variables of [compiler]. If found,
// returns its index, otherwise returns -1.
static int resolveLocal(Compiler* compiler, std::string_view name)
{
  // Look it up in the local scopes. Look in reverse order so that the most
  // nested variable is found first and shadows outer ones.
  for (int i = compiler->numLocals - 1; i >= 0; i--)
  {
    if (compiler->locals[i].name == name) return i;
  }

  return -1;
}

// Adds an upvalue to [compiler]'s function with the given properties. Does not
// add one if an upvalue for that variable is already in the list. Returns the
// index of the upvalue.
static int addUpvalue(Compiler* compiler, bool isLocal, int index)
{
  // Look for an existing one.
  for (int i = 0; i < compiler->fn->numUpvalues; i++)
  {
    CompilerUpvalue* upvalue = &compiler->upvalues[i];
    if (upvalue->index == index && upvalue->isLocal == isLocal) return i;
  }

  // If we got here, it's a new upvalue.
  if (compiler->fn->numUpvalues == MAX_UPVALUES)
  {
    error(compiler, "Function may not close over more than {} variables.",
          MAX_UPVALUES);
    return 0;
  }

  compiler->upvalues[compiler->fn->numUpvalues] = {isLocal, index};
  return compiler->fn->numUpvalues++;
}

// Attempts to look up [name] in the functions enclosing the one being compiled
// by [compiler]. If found, it adds an upvalue for it to this compiler's list
// of upvalues (unless it's already in there) and returns its index. If not
// found, returns -1.
//
// If the name is found outside of the immediately enclosing function, this
// will flatten the closure and add upvalues to all of the intermediate
// functions so that it gets walked down to this one.
//
// If it reaches a method boundary, this stops and returns -1 since methods do
// not close over local variables.
static int findUpvalue(Compiler* compiler, std::string_view name)
{
  // If we are at the top level, we didn't find it.
  if (compiler->parent == nullptr) return -1;

  // If we hit the method boundary (and the name isn't a static field), then
  // stop looking for it. We'll instead treat it as a self send.
  if (!name.starts_with('_') && compiler->parent->enclosingClass != nullptr) return -1;

  // See if it's a local variable in the immediately enclosing function.
  int local = resolveLocal(compiler->parent, name);
  if (local != -1)
  {
    // Mark the local as an upvalue so we know to close it when it goes out of
    // scope.
    compiler->parent->locals[local].isUpvalue = true;

    return addUpvalue(compiler, true, local);
  }

  // See if it's an upvalue in the immediately enclosing function. In other
  // words, if it's a local variable in a non-immediately enclosing function.
  // This "flattens" closures automatically: it adds upvalues to all of the
  // intermediate functions to get from the function where a local is declared
  // all the way into the possibly deeply nested function that is closing over
  // it.
  int upvalue = findUpvalue(compiler->parent, name);
  if (upvalue != -1)
  {
    return addUpvalue(compiler, false, upvalue);
  }

  // If we got here, we walked all the way up the parent chain and couldn't
  // find it.
  return -1;
}

// Look up [name] in the current scope to see what variable it refers to.
// Returns the variable either in local scope, or the enclosing function's
// upvalue list. Does not search the module scope. Returns a variable with
// index -1 if not found.
static Variable resolveNonmodule(Compiler* compiler, std::string_view name)
{
  // Look it up in the local scopes.
  Variable variable;
  variable.scope = Scope::Local;
  variable.index = resolveLocal(compiler, name);
  if (variable.index != -1) return variable;

  // Tt's not a local, so guess that it's an upvalue.
  variable.scope = Scope::Upvalue;
  variable.index = findUpvalue(compiler, name);
  return variable;
}

// Look up [name] in the current scope to see what variable it refers to.
// Returns the variable either in module scope, local scope, or the enclosing
// function's upvalue list. Returns a variable with index -1 if not found.
static Variable resolveName(Compiler* compiler, std::string_view name)
{
  Variable variable = resolveNonmodule(compiler, name);
  if (variable.index != -1) return variable;

  variable.scope = Scope::Module;
  variable.index = compiler->parser->module->variableNames.find(name);
  return variable;
}

static void loadLocal(Compiler* compiler, int slot)
{
  if (slot <= 8)
  {
    emitOp(compiler, static_cast<Code>(CODE_LOAD_LOCAL_0 + slot));
    return;
  }

  emitByteArg(compiler, CODE_LOAD_LOCAL, slot);
}

// Finishes [compiler], which is compiling a function, method, or chunk of top
// level code. If there is a parent compiler, then this emits code in the
// parent compiler to load the resulting function.
static ObjFn* endCompiler(Compiler* compiler, std::string_view debugName)
{
  // If we hit an error, don't finish the function since it's borked anyway.
  if (compiler->parser->hasError) return nullptr;

  // Mark the end of the bytecode. Since it may contain multiple early returns,
  // we can't rely on CODE_RETURN to tell us we're at the end.
  emitOp(compiler, CODE_END);

  compiler->fn->setName(debugName);

  // In the function that contains this one, load the resulting function object.
  if (compiler->parent != nullptr)
  {
    int constant = addConstant(compiler->parent, Value(compiler->fn));

    // Wrap the function in a closure. We do this even if it has no upvalues so
    // that the VM can uniformly assume all called objects are closures. This
    // makes creating a function a little slower, but makes invoking them
    // faster. Given that functions are invoked more often than they are
    // created, this is a win.
    emitShortArg(compiler->parent, CODE_CLOSURE, constant);

    // Emit arguments for each upvalue to know whether to capture a local or
    // an upvalue.
    for (int i = 0; i < compiler->fn->numUpvalues; i++)
    {
      emitByte(compiler->parent, compiler->upvalues[i].isLocal ? 1 : 0);
      emitByte(compiler->parent, compiler->upvalues[i].index);
    }
  }

  #if GOLDCREST_DEBUG_DUMP_COMPILED_CODE
    goldcrestDumpCode(compiler->vm(), compiler->fn);
  #endif

  return compiler->fn;
}

// Grammar ---------------------------------------------------------------------

enum class Precedence
{
  None,
  Lowest,
  Assignment,    // = +=
  Conditional,   // ?:
  LogicalOr,     // ||
  LogicalAnd,    // &&
  Equality,      // == !=
  Is,            // is
  Comparison,    // < > <= >=
  BitwiseOr,     // |
  BitwiseXor,    // ^
  BitwiseAnd,    // &
  BitwiseShift, // << >>
  Range,         // .. ...
  Term,          // + -
  Factor,        // * / %
  Unary,         // unary - ! ~
  Call,          // . () []
  Primary
};

using GrammarFn = void (*)(Compiler*, bool canAssign);

using SignatureFn = void (*)(Compiler* compiler, Signature* signature);

struct GrammarRule
{
  GrammarFn prefix = nullptr;
  GrammarFn infix = nullptr;
  SignatureFn method = nullptr;
  Precedence precedence = Precedence::None;
  std::string_view name = {};
};

// The precedence one step tighter than [precedence].
static constexpr Precedence tighter(Precedence precedence)
{
  return static_cast<Precedence>(std::to_underlying(precedence) + 1);
}

// Forward declarations since the grammar is recursive.
static const GrammarRule& getRule(TokenType type);
static void expression(Compiler* compiler);
static void statement(Compiler* compiler);
static void definition(Compiler* compiler);
static void parsePrecedence(Compiler* compiler, Precedence precedence);
static void callMethod(Compiler* compiler, int numArgs, std::string_view name);
static void loadCoreVariable(Compiler* compiler, std::string_view name);

// Replaces the placeholder argument for a previous CODE_JUMP or CODE_JUMP_IF
// instruction with an offset that jumps to the current end of bytecode.
static void patchJump(Compiler* compiler, int offset)
{
  // -2 to adjust for the bytecode for the jump offset itself.
  int jump = compiler->fn->code.count - offset - 2;
  if (jump >= MAX_JUMP) error(compiler, "Too much code to jump over.");

  compiler->fn->code[offset] = (jump >> 8) & 0xff;
  compiler->fn->code[offset + 1] = jump & 0xff;
}

// Parses a block body, after the initial "{" has been consumed.
//
// Returns true if it was a expression body, false if it was a statement body.
// (More precisely, returns true if a value was left on the stack. An empty
// block returns false.)
static bool finishBlock(Compiler* compiler)
{
  // Empty blocks do nothing.
  if (match(compiler, TokenType::RightBrace)) return false;

  // If there's no line after the "{", it's a single-expression body.
  if (!matchLine(compiler))
  {
    expression(compiler);
    consume(compiler, TokenType::RightBrace, "Expect '}' at end of block.");
    return true;
  }

  // Empty blocks (with just a newline inside) do nothing.
  if (match(compiler, TokenType::RightBrace)) return false;

  // Compile the definition list.
  do
  {
    definition(compiler);
    consumeLine(compiler, "Expect newline after statement.");
  }
  while (peek(compiler) != TokenType::RightBrace && peek(compiler) != TokenType::Eof);

  consume(compiler, TokenType::RightBrace, "Expect '}' at end of block.");
  return false;
}

// Parses a method or function body, after the initial "{" has been consumed.
//
// If [Compiler->isInitializer] is `true`, this is the body of a constructor
// initializer. In that case, this adds the code to ensure it returns `this`.
static void finishBody(Compiler* compiler)
{
  Nesting nesting(compiler, FUNCTION_NESTING);
  if (!nesting) return;

  bool isExpressionBody = finishBlock(compiler);

  if (compiler->isInitializer)
  {
    // If the initializer body evaluates to a value, discard it.
    if (isExpressionBody) emitOp(compiler, CODE_POP);

    // The receiver is always stored in the first local slot.
    emitOp(compiler, CODE_LOAD_LOCAL_0);
  }
  else if (!isExpressionBody)
  {
    // Implicitly return null in statement bodies.
    emitOp(compiler, CODE_NULL);
  }

  emitOp(compiler, CODE_RETURN);
}

// The VM can only handle a certain number of parameters, so check that we
// haven't exceeded that and give a usable error.
static void validateNumParameters(Compiler* compiler, int numArgs)
{
  if (numArgs == MAX_PARAMETERS + 1)
  {
    // Only show an error at exactly max + 1 so that we can keep parsing the
    // parameters and minimize cascaded errors.
    error(compiler, "Methods cannot have more than {} parameters.",
          MAX_PARAMETERS);
  }
}

// Parses the rest of a comma-separated parameter list after the opening
// delimeter. Updates `arity` in [signature] with the number of parameters.
static void finishParameterList(Compiler* compiler, Signature* signature)
{
  do
  {
    ignoreNewlines(compiler);
    validateNumParameters(compiler, ++signature->arity);

    // Define a local variable in the method for the parameter.
    declareNamedVariable(compiler);
  }
  while (match(compiler, TokenType::Comma));
}

// Gets the symbol for a method called [name].
static int methodSymbol(Compiler* compiler, std::string_view name)
{
  int symbol = compiler->vm()->methodSymbol(name);

  if (symbol > MAX_METHODS)
  {
    error(compiler, "Method limit of {} reached.", MAX_METHODS);
  }

  return symbol;
}

// The full name of a method, like "foo(_,_)".
class SignatureText
{
public:
  explicit SignatureText(const Signature& signature);

  // [numParams] "_" surrounded by [leftBracket] and [rightBracket].
  void appendParameters(int numParams, char leftBracket, char rightBracket)
  {
    append({&leftBracket, 1});

    // This function may be called with too many parameters. When that happens,
    // a compile error has already been reported, but we need to make sure we
    // don't overflow the string too, hence the MAX_PARAMETERS check.
    for (int i = 0; i < numParams && i < MAX_PARAMETERS; i++)
    {
      append(i > 0 ? ",_" : "_");
    }

    append({&rightBracket, 1});
  }

  void append(std::string_view text)
  {
    ASSERT(length_ + text.size() <= sizeof(text_), "Signature too long.");
    length_ += text.copy(text_ + length_, sizeof(text_) - length_);
  }

  operator std::string_view() const { return {text_, length_}; }

private:
  // With room for what debug messages and attributes add to it.
  char text_[MAX_METHOD_SIGNATURE + 32];
  size_t length_ = 0;
};

SignatureText::SignatureText(const Signature& signature)
{
  if (signature.type == SignatureType::Initializer) append("init ");
  append(signature.name);

  switch (signature.type)
  {
    case SignatureType::Method:
    case SignatureType::Initializer:
      appendParameters(signature.arity, '(', ')');
      break;

    case SignatureType::Getter:
      // The signature is just the name.
      break;

    case SignatureType::Setter:
      append("=");
      appendParameters(1, '(', ')');
      break;

    case SignatureType::Subscript:
      appendParameters(signature.arity, '[', ']');
      break;

    case SignatureType::SubscriptSetter:
      appendParameters(signature.arity - 1, '[', ']');
      append("=");
      appendParameters(1, '(', ')');
      break;
  }
}

// Gets the symbol for a method with [signature].
static int signatureSymbol(Compiler* compiler, const Signature& signature)
{
  return methodSymbol(compiler, SignatureText(signature));
}

// Returns a signature with [type] whose name is from the last consumed token.
static Signature signatureFromToken(Compiler* compiler, SignatureType type)
{
  // Get the token for the method name.
  std::string_view name = compiler->parser->previous.text;

  if (name.size() > MAX_METHOD_NAME)
  {
    error(compiler, "Method names cannot be longer than {} characters.",
          MAX_METHOD_NAME);
    name = name.substr(0, MAX_METHOD_NAME);
  }

  return {name, type};
}

// Returns true if a named argument, `name: value`, is next. A keyword is a valid
// name: a ":" has no other meaning after one here.
static bool peekNamedArgument(Compiler* compiler)
{
  TokenType type = peek(compiler);
  bool isName = type == TokenType::Name ||
                (type >= TokenType::Break && type <= TokenType::While);
  return isName && peekNext(compiler) == TokenType::Colon;
}

// Compiles the named arguments at the end of an argument list. Together they are
// a single argument, a map: `a: 1, b: 2` is compiled as `{"a": 1, "b": 2}`.
static void namedArguments(Compiler* compiler)
{
  loadCoreVariable(compiler, "Map");
  callMethod(compiler, 0, "new()");

  Buffer<std::string_view> names(compiler->vm());
  do
  {
    ignoreNewlines(compiler);

    // Allow a trailing comma, as in a map.
    if (peek(compiler) == TokenType::RightParen) break;

    if (!peekNamedArgument(compiler))
    {
      error(compiler, "Arguments without a name go before those with one.");
      expression(compiler);
      emitOp(compiler, CODE_POP);
      continue;
    }

    nextToken(compiler->parser);
    std::string_view name = compiler->parser->previous.text;
    if (std::ranges::contains(names, name))
    {
      error(compiler, "There is an argument with this name already.");
    }
    names.write(name);
    emitConstant(compiler, Value(ObjString::create(compiler->vm(), name)));

    consume(compiler, TokenType::Colon, "Expect ':' after argument name.");
    ignoreNewlines(compiler);
    expression(compiler);
    callMethod(compiler, 2, "addCore_(_,_)");
  }
  while (match(compiler, TokenType::Comma));
}

// Parses a comma-separated list of arguments. Modifies [signature] to include
// the arity of the argument list.
static void finishArgumentList(Compiler* compiler, Signature* signature)
{
  do
  {
    ignoreNewlines(compiler);
    validateNumParameters(compiler, ++signature->arity);

    // Named arguments come last. A subscript cannot have them.
    if (signature->type == SignatureType::Method && peekNamedArgument(compiler))
    {
      namedArguments(compiler);
      break;
    }

    expression(compiler);
  }
  while (match(compiler, TokenType::Comma));

  // Allow a newline before the closing delimiter.
  ignoreNewlines(compiler);
}

// Emits the call of the method [symbol] with [numArgs].
static void emitCall(Compiler* compiler, int numArgs, int symbol)
{
  // Some methods have an instruction of their own.
  const bool isDirect = symbol < static_cast<int>(std::size(DIRECT_METHODS));
  emitShortArg(compiler,
               static_cast<Code>(isDirect ? CODE_ADD + symbol
                                          : CODE_CALL_0 + numArgs), symbol);
}

// Compiles a method call with [signature] using [instruction].
static void callSignature(Compiler* compiler, Code instruction,
                          const Signature& signature)
{
  int symbol = signatureSymbol(compiler, signature);

  // An error has been reported already if there are too many arguments, but
  // there has to be an instruction.
  int numArgs = std::min(signature.arity, MAX_PARAMETERS);

  if (instruction == CODE_CALL_0)
  {
    emitCall(compiler, numArgs, symbol);
  }
  else
  {
    emitShortArg(compiler, static_cast<Code>(instruction + numArgs), symbol);

    // Super calls need to be statically bound to the class's superclass. This
    // ensures we call the right method even when a method containing a super
    // call is inherited by another subclass.
    //
    // We bind it at class definition time by storing a reference to the
    // superclass in a constant. So, here, we create a slot in the constant
    // table and store nullptr in it. When the method is bound, we'll look up the
    // superclass then and store it in the constant slot.
    emitShort(compiler, addConstant(compiler, NULL_VAL));
  }
}

// Compiles a method call with [numArgs] for a method with [name].
static void callMethod(Compiler* compiler, int numArgs, std::string_view name)
{
  emitCall(compiler, numArgs, methodSymbol(compiler, name));
}

// Compiles the block argument of a call to [called], after its "{" has been
// consumed.
//
// This is not a part of the function that compiles the call, so that a call
// without a block does not need room for a [Compiler] on the stack.
NOINLINE static void blockArgument(Compiler* compiler, const Signature& called)
{
  Compiler fnCompiler(compiler->parser, compiler, false);

  // Make a dummy signature to track the arity.
  Signature fnSignature = {"", SignatureType::Method};

  // Parse the parameter list, if any.
  if (match(compiler, TokenType::Pipe))
  {
    finishParameterList(&fnCompiler, &fnSignature);
    consume(compiler, TokenType::Pipe, "Expect '|' after function parameters.");
  }

  fnCompiler.fn->arity = fnSignature.arity;

  finishBody(&fnCompiler);

  // Name the function based on the method its passed to.
  SignatureText blockName(called);
  blockName.append(" block argument");

  endCompiler(&fnCompiler, blockName);
}

// Compiles an (optional) argument list for a method call with [methodSignature]
// and then calls it.
static void methodCall(Compiler* compiler, Code instruction,
                       Signature* signature)
{
  // Make a new signature that contains the updated arity and type based on
  // the arguments we find.
  Signature called = {signature->name, SignatureType::Getter};

  // Parse the argument list, if any.
  if (match(compiler, TokenType::LeftParen))
  {
    called.type = SignatureType::Method;

    // Allow new line before an empty argument list
    ignoreNewlines(compiler);

    // Allow empty an argument list.
    if (peek(compiler) != TokenType::RightParen)
    {
      finishArgumentList(compiler, &called);
    }
    consume(compiler, TokenType::RightParen, "Expect ')' after arguments.");
  }

  // Parse the block argument, if any.
  if (match(compiler, TokenType::LeftBrace))
  {
    // Include the block argument in the arity.
    called.type = SignatureType::Method;
    called.arity++;

    blockArgument(compiler, called);
  }

  // TODO: Allow Grace-style mixfix methods?

  // If this is a super() call for an initializer, make sure we got an actual
  // argument list.
  if (signature->type == SignatureType::Initializer)
  {
    if (called.type != SignatureType::Method)
    {
      error(compiler, "A superclass constructor must have an argument list.");
    }

    called.type = SignatureType::Initializer;
  }

  callSignature(compiler, instruction, called);
}

// Compiles the rest of an assignment like "target += value", after the "+=" has
// been consumed. The value of the target is on the stack; what to assign to it
// takes its place.
static void operatorAssignment(Compiler* compiler)
{
  std::string_view name = compiler->parser->previous.text;
  name.remove_suffix(1);

  ignoreNewlines(compiler);
  expression(compiler);
  callSignature(compiler, CODE_CALL_0, {name, SignatureType::Method, 1});
}

// Compiles a call whose name is the previously consumed token. This includes
// getters, method calls with arguments, and setter calls.
static void namedCall(Compiler* compiler, bool canAssign, Code instruction)
{
  // Get the token for the method name.
  Signature signature = signatureFromToken(compiler, SignatureType::Getter);

  if (canAssign && match(compiler, TokenType::Eq))
  {
    ignoreNewlines(compiler);

    // Build the setter signature.
    signature.type = SignatureType::Setter;
    signature.arity = 1;

    // Compile the assigned value.
    expression(compiler);
    callSignature(compiler, instruction, signature);
  }
  else if (canAssign && match(compiler, TokenType::OperatorEq))
  {
    // Call the getter on a copy of the receiver, and the setter on the receiver.
    emitByteArg(compiler, CODE_COPY, 0);
    callSignature(compiler, instruction, signature);
    operatorAssignment(compiler);

    signature.type = SignatureType::Setter;
    signature.arity = 1;
    callSignature(compiler, instruction, signature);
  }
  else
  {
    methodCall(compiler, instruction, &signature);
    allowLineBeforeDot(compiler);
  }
}

// Emits the code to load [variable] onto the stack.
static void loadVariable(Compiler* compiler, Variable variable)
{
  switch (variable.scope)
  {
    case Scope::Local:
      loadLocal(compiler, variable.index);
      break;
    case Scope::Upvalue:
      emitByteArg(compiler, CODE_LOAD_UPVALUE, variable.index);
      break;
    case Scope::Module:
      emitShortArg(compiler, CODE_LOAD_MODULE_VAR, variable.index);
      break;
    default:
      UNREACHABLE();
  }
}

// Emits the code to store the top of the stack in [variable].
static void storeVariable(Compiler* compiler, Variable variable)
{
  switch (variable.scope)
  {
    case Scope::Local:
      emitByteArg(compiler, CODE_STORE_LOCAL, variable.index);
      break;
    case Scope::Upvalue:
      emitByteArg(compiler, CODE_STORE_UPVALUE, variable.index);
      break;
    case Scope::Module:
      emitShortArg(compiler, CODE_STORE_MODULE_VAR, variable.index);
      break;
    default:
      UNREACHABLE();
  }
}

// Loads the receiver of the currently enclosing method. Correctly handles
// functions defined inside methods.
static void loadThis(Compiler* compiler)
{
  loadVariable(compiler, resolveNonmodule(compiler, "this"));
}

// Pushes the value for a module-level variable implicitly imported from core.
static void loadCoreVariable(Compiler* compiler, std::string_view name)
{
  int symbol = compiler->parser->module->variableNames.find(name);
  ASSERT(symbol != -1, "Should have already defined core name.");
  emitShortArg(compiler, CODE_LOAD_MODULE_VAR, symbol);
}

// A parenthesized expression.
static void grouping(Compiler* compiler, bool canAssign)
{
  expression(compiler);
  consume(compiler, TokenType::RightParen, "Expect ')' after expression.");
}

// A list literal.
static void list(Compiler* compiler, bool canAssign)
{
  // Instantiate a new list.
  loadCoreVariable(compiler, "List");
  callMethod(compiler, 0, "new()");

  // Compile the list elements. Each one compiles to a ".add()" call.
  do
  {
    ignoreNewlines(compiler);

    // Stop if we hit the end of the list.
    if (peek(compiler) == TokenType::RightBracket) break;

    // The element.
    expression(compiler);
    callMethod(compiler, 1, "addCore_(_)");
  } while (match(compiler, TokenType::Comma));

  // Allow newlines before the closing ']'.
  ignoreNewlines(compiler);
  consume(compiler, TokenType::RightBracket, "Expect ']' after list elements.");
}

// A map literal.
static void map(Compiler* compiler, bool canAssign)
{
  // Instantiate a new map.
  loadCoreVariable(compiler, "Map");
  callMethod(compiler, 0, "new()");

  // Compile the map elements. Each one is compiled to just invoke the
  // subscript setter on the map.
  do
  {
    ignoreNewlines(compiler);

    // Stop if we hit the end of the map.
    if (peek(compiler) == TokenType::RightBrace) break;

    // The key.
    parsePrecedence(compiler, Precedence::Unary);
    consume(compiler, TokenType::Colon, "Expect ':' after map key.");
    ignoreNewlines(compiler);

    // The value.
    expression(compiler);
    callMethod(compiler, 2, "addCore_(_,_)");
  } while (match(compiler, TokenType::Comma));

  // Allow newlines before the closing '}'.
  ignoreNewlines(compiler);
  consume(compiler, TokenType::RightBrace, "Expect '}' after map entries.");
}

// Unary operators like `-foo`.
static void unaryOp(Compiler* compiler, bool canAssign)
{
  const GrammarRule& rule = getRule(compiler->parser->previous.type);

  ignoreNewlines(compiler);

  // Compile the argument.
  parsePrecedence(compiler, tighter(Precedence::Unary));

  // Call the operator method on the left-hand side.
  callMethod(compiler, 0, rule.name);
}

static void boolean(Compiler* compiler, bool canAssign)
{
  emitOp(compiler,
      compiler->parser->previous.type == TokenType::False ? CODE_FALSE : CODE_TRUE);
}

// Walks the compiler chain to find the compiler for the nearest class
// enclosing this one. Returns nullptr if not currently inside a class definition.
static Compiler* getEnclosingClassCompiler(Compiler* compiler)
{
  while (compiler != nullptr)
  {
    if (compiler->enclosingClass != nullptr) return compiler;
    compiler = compiler->parent;
  }

  return nullptr;
}

// Walks the compiler chain to find the nearest class enclosing this one.
// Returns nullptr if not currently inside a class definition.
static ClassInfo* getEnclosingClass(Compiler* compiler)
{
  compiler = getEnclosingClassCompiler(compiler);
  return compiler == nullptr ? nullptr : compiler->enclosingClass;
}

static void field(Compiler* compiler, bool canAssign)
{
  // Initialize it with a fake value so we can keep parsing and minimize the
  // number of cascaded errors.
  int field = MAX_FIELDS;

  ClassInfo* enclosingClass = getEnclosingClass(compiler);

  if (enclosingClass == nullptr)
  {
    error(compiler, "Cannot reference a field outside of a class definition.");
  }
  else if (enclosingClass->isForeign)
  {
    error(compiler, "Cannot define fields in a foreign class.");
  }
  else if (enclosingClass->inStatic)
  {
    error(compiler, "Cannot use an instance field in a static method.");
  }
  else
  {
    // Look up the field, or implicitly define it.
    field = enclosingClass->fields.ensure(compiler->parser->previous.text);

    if (field >= MAX_FIELDS)
    {
      error(compiler, "A class can only have {} fields.", MAX_FIELDS);
    }
  }

  // If we're directly inside a method, use a more optimal instruction.
  bool isInMethod = compiler->parent != nullptr &&
                    compiler->parent->enclosingClass == enclosingClass;
  auto emitAccess = [&](Code direct, Code general)
  {
    if (!isInMethod) loadThis(compiler);
    emitByteArg(compiler, isInMethod ? direct : general, field);
  };

  // If there's an "=" after a field name, it's an assignment.
  if (canAssign && match(compiler, TokenType::Eq))
  {
    expression(compiler);
    emitAccess(CODE_STORE_FIELD_THIS, CODE_STORE_FIELD);
  }
  else
  {
    emitAccess(CODE_LOAD_FIELD_THIS, CODE_LOAD_FIELD);
    if (canAssign && match(compiler, TokenType::OperatorEq))
    {
      operatorAssignment(compiler);
      emitAccess(CODE_STORE_FIELD_THIS, CODE_STORE_FIELD);
    }
  }

  allowLineBeforeDot(compiler);
}

// Compiles a read or assignment to [variable].
static void bareName(Compiler* compiler, bool canAssign, Variable variable)
{
  // If there's an "=" after a bare name, it's a variable assignment.
  if (canAssign && match(compiler, TokenType::Eq))
  {
    // Compile the right-hand side.
    expression(compiler);
    storeVariable(compiler, variable);
    return;
  }

  loadVariable(compiler, variable);

  if (canAssign && match(compiler, TokenType::OperatorEq))
  {
    operatorAssignment(compiler);
    storeVariable(compiler, variable);
    return;
  }

  allowLineBeforeDot(compiler);
}

static void staticField(Compiler* compiler, bool canAssign)
{
  Compiler* classCompiler = getEnclosingClassCompiler(compiler);
  if (classCompiler == nullptr)
  {
    error(compiler, "Cannot use a static field outside of a class definition.");
    return;
  }

  // Look up the name in the scope chain.
  const Token& token = compiler->parser->previous;

  // If this is the first time we've seen this static field, implicitly
  // define it as a variable in the scope surrounding the class definition.
  if (resolveLocal(classCompiler, token.text) == -1)
  {
    int symbol = declareVariable(classCompiler, nullptr);

    // Implicitly initialize it to null.
    emitOp(classCompiler, CODE_NULL);
    defineVariable(classCompiler, symbol);
  }

  // It definitely exists now, so resolve it properly. This is different from
  // the above resolveLocal() call because we may have already closed over it
  // as an upvalue.
  Variable variable = resolveName(compiler, token.text);
  bareName(compiler, canAssign, variable);
}

// Remembers the local variable that [name] may be meant to be, if there is one.
// [symbol] is the module variable it is taken for.
static void noteNearLocal(Compiler* compiler, int symbol, std::string_view name)
{
  NearestName nearest(name);
  for (Compiler* outer = compiler; outer != nullptr; outer = outer->parent)
  {
    for (int i = outer->numLocals - 1; i >= 0; i--)
    {
      nearest.offerVariable(outer->locals[i].name);
    }

    // A method does not see the variables outside of its class.
    if (outer->enclosingClass != nullptr) break;
  }

  if (nearest.name().empty()) return;
  compiler->parser->nearLocals.write({symbol, nearest.name()});
}

// Compiles a variable name or method call with an implicit receiver.
static void name(Compiler* compiler, bool canAssign)
{
  // Look for the name in the scope chain up to the nearest enclosing method.
  const Token& token = compiler->parser->previous;

  Variable variable = resolveNonmodule(compiler, token.text);
  if (variable.index != -1)
  {
    bareName(compiler, canAssign, variable);
    return;
  }

  // TODO: The fact that we return above here if the variable is known and parse
  // an optional argument list below if not means that the grammar is not
  // context-free. A line of code in a method like "someName(foo)" is a parse
  // error if "someName" is a defined variable in the surrounding scope and not
  // if it isn't. Fix this. One option is to have "someName(foo)" always
  // resolve to a self-call if there is an argument list, but that makes
  // getters a little confusing.

  // If we're inside a method and the name is lowercase, treat it as a method
  // on this.
  if (goldcrestIsLocalName(token.text) && getEnclosingClass(compiler) != nullptr)
  {
    loadThis(compiler);
    namedCall(compiler, canAssign, CODE_CALL_0);
    return;
  }

  // Otherwise, look for a module-level variable with the name.
  variable.scope = Scope::Module;
  variable.index = compiler->parser->module->variableNames.find(token.text);
  if (variable.index == -1)
  {
    // Implicitly define a module-level variable in
    // the hopes that we get a real definition later.
    variable.index = compiler->parser->module->declare(token.text, token.line);

    if (variable.index == -2)
    {
      error(compiler, "Too many module variables defined.");
    }
    else
    {
      noteNearLocal(compiler, variable.index, token.text);
    }
  }

  bareName(compiler, canAssign, variable);
}

static void null(Compiler* compiler, bool canAssign)
{
  emitOp(compiler, CODE_NULL);
}

// A number or string literal.
static void literal(Compiler* compiler, bool canAssign)
{
  emitConstant(compiler, compiler->parser->previous.value);
}

// A string literal that contains interpolated expressions.
//
// Interpolation is syntactic sugar for calling ".join()" on a list. So the
// string:
//
//     "a %(b + c) d"
//
// is compiled roughly like:
//
//     ["a ", b + c, " d"].join()
static void stringInterpolation(Compiler* compiler, bool canAssign)
{
  // Instantiate a new list.
  loadCoreVariable(compiler, "List");
  callMethod(compiler, 0, "new()");

  do
  {
    // The opening string part.
    literal(compiler, false);
    callMethod(compiler, 1, "addCore_(_)");

    // The interpolated expression. With a format, it is an argument of
    // "String.format_(_,_)".
    const std::string_view format = compiler->parser->previous.format;
    if (!format.empty()) loadCoreVariable(compiler, "String");
    ignoreNewlines(compiler);
    expression(compiler);
    if (!format.empty())
    {
      emitConstant(compiler, Value(ObjString::create(compiler->vm(), format)));
      callMethod(compiler, 2, "format_(_,_)");
    }
    callMethod(compiler, 1, "addCore_(_)");

    ignoreNewlines(compiler);
  } while (match(compiler, TokenType::Interpolation));

  // The trailing string part.
  consume(compiler, TokenType::String, "Expect end of string interpolation.");
  literal(compiler, false);
  callMethod(compiler, 1, "addCore_(_)");

  // The list of interpolated parts.
  callMethod(compiler, 0, "join()");
}

static void super_(Compiler* compiler, bool canAssign)
{
  ClassInfo* enclosingClass = getEnclosingClass(compiler);
  if (enclosingClass == nullptr)
  {
    error(compiler, "Cannot use 'super' outside of a method.");
  }

  loadThis(compiler);

  // TODO: Super operator calls.
  // TODO: There's no syntax for invoking a superclass constructor with a
  // different name from the enclosing one. Figure that out.

  // See if it's a named super call, or an unnamed one.
  if (match(compiler, TokenType::Dot))
  {
    // Compile the superclass call.
    consume(compiler, TokenType::Name, "Expect method name after 'super.'.");
    namedCall(compiler, canAssign, CODE_SUPER_0);
  }
  else if (enclosingClass != nullptr)
  {
    // No explicit name, so use the name of the enclosing method. Make sure we
    // check that enclosingClass isn't nullptr first. We've already reported the
    // error, but we don't want to crash here.
    methodCall(compiler, CODE_SUPER_0, enclosingClass->signature);
  }
}

static void this_(Compiler* compiler, bool canAssign)
{
  if (getEnclosingClass(compiler) == nullptr)
  {
    error(compiler, "Cannot use 'this' outside of a method.");
    return;
  }

  loadThis(compiler);
}

// Subscript or "array indexing" operator like `foo[bar]`.
static void subscript(Compiler* compiler, bool canAssign)
{
  Signature signature = {"", SignatureType::Subscript};

  // Parse the argument list.
  finishArgumentList(compiler, &signature);
  consume(compiler, TokenType::RightBracket, "Expect ']' after arguments.");

  allowLineBeforeDot(compiler);

  if (canAssign && match(compiler, TokenType::Eq))
  {
    signature.type = SignatureType::SubscriptSetter;

    // Compile the assigned value.
    validateNumParameters(compiler, ++signature.arity);
    expression(compiler);
  }
  else if (canAssign && match(compiler, TokenType::OperatorEq))
  {
    // Get the element with copies of the receiver and the arguments.
    int numArgs = std::min(signature.arity, MAX_PARAMETERS);
    for (int i = 0; i <= numArgs; i++)
    {
      emitByteArg(compiler, CODE_COPY, numArgs);
    }
    callSignature(compiler, CODE_CALL_0, signature);
    operatorAssignment(compiler);

    signature.type = SignatureType::SubscriptSetter;
    validateNumParameters(compiler, ++signature.arity);
  }

  callSignature(compiler, CODE_CALL_0, signature);
}

static void call(Compiler* compiler, bool canAssign)
{
  ignoreNewlines(compiler);
  consume(compiler, TokenType::Name, "Expect method name after '.'.");
  namedCall(compiler, canAssign, CODE_CALL_0);
}

static void and_(Compiler* compiler, bool canAssign)
{
  ignoreNewlines(compiler);

  // Skip the right argument if the left is false.
  int jump = emitJump(compiler, CODE_AND);
  parsePrecedence(compiler, Precedence::LogicalAnd);
  patchJump(compiler, jump);
}

static void or_(Compiler* compiler, bool canAssign)
{
  ignoreNewlines(compiler);

  // Skip the right argument if the left is true.
  int jump = emitJump(compiler, CODE_OR);
  parsePrecedence(compiler, Precedence::LogicalOr);
  patchJump(compiler, jump);
}

static void conditional(Compiler* compiler, bool canAssign)
{
  // Ignore newline after '?'.
  ignoreNewlines(compiler);

  // Jump to the else branch if the condition is false.
  int ifJump = emitJump(compiler, CODE_JUMP_IF);

  // Compile the then branch.
  parsePrecedence(compiler, Precedence::Conditional);

  consume(compiler, TokenType::Colon,
          "Expect ':' after then branch of conditional operator.");
  ignoreNewlines(compiler);

  // Jump over the else branch when the if branch is taken.
  int elseJump = emitJump(compiler, CODE_JUMP);

  // Compile the else branch.
  patchJump(compiler, ifJump);

  parsePrecedence(compiler, Precedence::Assignment);

  // Patch the jump over the else.
  patchJump(compiler, elseJump);
}

static void infixOp(Compiler* compiler, bool canAssign)
{
  const GrammarRule& rule = getRule(compiler->parser->previous.type);

  // An infix operator cannot end an expression.
  ignoreNewlines(compiler);

  // Compile the right-hand side.
  parsePrecedence(compiler, tighter(rule.precedence));

  // Call the operator method on the left-hand side.
  Signature signature = {rule.name, SignatureType::Method, 1};
  callSignature(compiler, CODE_CALL_0, signature);
}

// Compiles a method signature for an infix operator.
static void infixSignature(Compiler* compiler, Signature* signature)
{
  // Add the RHS parameter.
  signature->type = SignatureType::Method;
  signature->arity = 1;

  // Parse the parameter name.
  consume(compiler, TokenType::LeftParen, "Expect '(' after operator name.");
  declareNamedVariable(compiler);
  consume(compiler, TokenType::RightParen, "Expect ')' after parameter name.");
}

// Compiles a method signature for an unary operator (i.e. "!").
static void unarySignature(Compiler* compiler, Signature* signature)
{
  // Do nothing. The name is already complete.
  signature->type = SignatureType::Getter;
}

// Compiles a method signature for an operator that can either be unary or
// infix (i.e. "-").
static void mixedSignature(Compiler* compiler, Signature* signature)
{
  signature->type = SignatureType::Getter;

  // If there is a parameter, it's an infix operator, otherwise it's unary.
  if (match(compiler, TokenType::LeftParen))
  {
    // Add the RHS parameter.
    signature->type = SignatureType::Method;
    signature->arity = 1;

    // Parse the parameter name.
    declareNamedVariable(compiler);
    consume(compiler, TokenType::RightParen, "Expect ')' after parameter name.");
  }
}

// Compiles an optional setter parameter in a method [signature].
//
// Returns `true` if it was a setter.
static bool maybeSetter(Compiler* compiler, Signature* signature)
{
  // See if it's a setter.
  if (!match(compiler, TokenType::Eq)) return false;

  // It's a setter.
  if (signature->type == SignatureType::Subscript)
  {
    signature->type = SignatureType::SubscriptSetter;
  }
  else
  {
    signature->type = SignatureType::Setter;
  }

  // Parse the value parameter.
  consume(compiler, TokenType::LeftParen, "Expect '(' after '='.");
  declareNamedVariable(compiler);
  consume(compiler, TokenType::RightParen, "Expect ')' after parameter name.");

  signature->arity++;

  return true;
}

// Compiles a method signature for a subscript operator.
static void subscriptSignature(Compiler* compiler, Signature* signature)
{
  signature->type = SignatureType::Subscript;

  // The signature currently has "[" as its name since that was the token that
  // matched it. Clear that out.
  signature->name = {};

  // Parse the parameters inside the subscript.
  finishParameterList(compiler, signature);
  consume(compiler, TokenType::RightBracket, "Expect ']' after parameters.");

  maybeSetter(compiler, signature);
}

// Parses an optional parenthesized parameter list. Updates `type` and `arity`
// in [signature] to match what was parsed.
static void parameterList(Compiler* compiler, Signature* signature)
{
  // The parameter list is optional.
  if (!match(compiler, TokenType::LeftParen)) return;

  signature->type = SignatureType::Method;

  // Allow new line before an empty argument list
  ignoreNewlines(compiler);

  // Allow an empty parameter list.
  if (match(compiler, TokenType::RightParen)) return;

  finishParameterList(compiler, signature);
  consume(compiler, TokenType::RightParen, "Expect ')' after parameters.");
}

// Compiles a method signature for a named method or setter.
static void namedSignature(Compiler* compiler, Signature* signature)
{
  signature->type = SignatureType::Getter;

  // If it's a setter, it can't also have a parameter list.
  if (maybeSetter(compiler, signature)) return;

  // Regular named method with an optional parameter list.
  parameterList(compiler, signature);
}

// Compiles a method signature for a constructor.
static void constructorSignature(Compiler* compiler, Signature* signature)
{
  consume(compiler, TokenType::Name, "Expect constructor name after 'construct'.");

  // Capture the name.
  *signature = signatureFromToken(compiler, SignatureType::Initializer);

  if (match(compiler, TokenType::Eq))
  {
    error(compiler, "A constructor cannot be a setter.");
  }

  if (!match(compiler, TokenType::LeftParen))
  {
    error(compiler, "A constructor cannot be a getter.");
    return;
  }

  // Allow an empty parameter list.
  if (match(compiler, TokenType::RightParen)) return;

  finishParameterList(compiler, signature);
  consume(compiler, TokenType::RightParen, "Expect ')' after parameters.");
}

// This table defines all of the parsing rules for the prefix and infix
// expressions in the grammar. Expressions are parsed using a Pratt parser.
//
// See: http://journal.stuffwithstuff.com/2011/03/19/pratt-parsers-expression-parsing-made-easy/
static constexpr GrammarRule infixOperator(Precedence precedence,
                                           std::string_view name)
{
  return {nullptr, infixOp, infixSignature, precedence, name};
}

static constexpr GrammarRule prefixOperator(std::string_view name)
{
  return {unaryOp, nullptr, unarySignature, Precedence::None, name};
}

// The rules by [TokenType]. A token that isn't here begins no expression and
// continues none.
static constexpr auto rules = []
{
  using enum Precedence;
  using T = TokenType;

  std::array<GrammarRule, std::to_underlying(T::Eof) + 1> rules = {};
  auto set = [&rules](TokenType type, GrammarRule rule)
  {
    rules[std::to_underlying(type)] = rule;
  };

  set(T::LeftParen,     {.prefix = grouping});
  set(T::LeftBracket,   {.prefix = list, .infix = subscript, .method = subscriptSignature, .precedence = Call});
  set(T::LeftBrace,     {.prefix = map});
  set(T::Dot,           {.infix = call, .precedence = Call});
  set(T::DotDot,        infixOperator(Range, ".."));
  set(T::DotDotDot,     infixOperator(Range, "..."));
  set(T::Star,          infixOperator(Factor, "*"));
  set(T::Slash,         infixOperator(Factor, "/"));
  set(T::Percent,       infixOperator(Factor, "%"));
  set(T::Plus,          infixOperator(Term, "+"));
  set(T::Minus,         {unaryOp, infixOp, mixedSignature, Term, "-"});
  set(T::LtLt,          infixOperator(BitwiseShift, "<<"));
  set(T::GtGt,          infixOperator(BitwiseShift, ">>"));
  set(T::Pipe,          infixOperator(BitwiseOr, "|"));
  set(T::PipePipe,      {.infix = or_, .precedence = LogicalOr});
  set(T::Caret,         infixOperator(BitwiseXor, "^"));
  set(T::Amp,           infixOperator(BitwiseAnd, "&"));
  set(T::AmpAmp,        {.infix = and_, .precedence = LogicalAnd});
  set(T::Bang,          prefixOperator("!"));
  set(T::Tilde,         prefixOperator("~"));
  set(T::Question,      {.infix = conditional, .precedence = Assignment});
  set(T::Lt,            infixOperator(Comparison, "<"));
  set(T::Gt,            infixOperator(Comparison, ">"));
  set(T::LtEq,          infixOperator(Comparison, "<="));
  set(T::GtEq,          infixOperator(Comparison, ">="));
  set(T::EqEq,          infixOperator(Equality, "=="));
  set(T::BangEq,        infixOperator(Equality, "!="));
  set(T::Construct,     {.method = constructorSignature});
  set(T::False,         {.prefix = boolean});
  set(T::Is,            infixOperator(Is, "is"));
  set(T::Null,          {.prefix = null});
  set(T::Super,         {.prefix = super_});
  set(T::This,          {.prefix = this_});
  set(T::True,          {.prefix = boolean});
  set(T::Field,         {.prefix = field});
  set(T::StaticField,   {.prefix = staticField});
  set(T::Name,          {.prefix = name, .method = namedSignature});
  set(T::Number,        {.prefix = literal});
  set(T::String,        {.prefix = literal});
  set(T::Interpolation, {.prefix = stringInterpolation});

  return rules;
}();

// Gets the [GrammarRule] associated with tokens of [type].
static const GrammarRule& getRule(TokenType type)
{
  return rules[std::to_underlying(type)];
}

// The main entrypoint for the top-down operator precedence parser.
static void parsePrecedence(Compiler* compiler, Precedence precedence)
{
  Nesting nesting(compiler);
  if (!nesting) return;

  nextToken(compiler->parser);
  GrammarFn prefix = getRule(compiler->parser->previous.type).prefix;

  if (prefix == nullptr)
  {
    error(compiler, "Expected expression.");
    return;
  }

  // Track if the precendence of the surrounding expression is low enough to
  // allow an assignment inside this one. We can't compile an assignment like
  // a normal expression because it requires us to handle the LHS specially --
  // it needs to be an lvalue, not an rvalue. So, for each of the kinds of
  // expressions that are valid lvalues -- names, subscripts, fields, etc. --
  // we pass in whether or not it appears in a context loose enough to allow
  // "=". If so, it will parse the "=" itself and handle it appropriately.
  bool canAssign = precedence <= Precedence::Conditional;
  prefix(compiler, canAssign);

  while (precedence <= getRule(compiler->parser->current.type).precedence)
  {
    nextToken(compiler->parser);
    GrammarFn infix = getRule(compiler->parser->previous.type).infix;
    infix(compiler, canAssign);
  }
}

// Parses an expression. Unlike statements, expressions leave a resulting value
// on the stack.
static void expression(Compiler* compiler)
{
  parsePrecedence(compiler, Precedence::Lowest);
}

// Returns the number of bytes for the arguments to the instruction
// at [ip] in [fn]'s bytecode.
static int getByteCountForArguments(const uint8_t* bytecode,
                            const Value* constants, int ip)
{
  Code instruction = static_cast<Code>(bytecode[ip]);
  switch (instruction)
  {
    case CODE_NULL:
    case CODE_FALSE:
    case CODE_TRUE:
    case CODE_POP:
    case CODE_CLOSE_UPVALUE:
    case CODE_RETURN:
    case CODE_END:
    case CODE_LOAD_LOCAL_0:
    case CODE_LOAD_LOCAL_1:
    case CODE_LOAD_LOCAL_2:
    case CODE_LOAD_LOCAL_3:
    case CODE_LOAD_LOCAL_4:
    case CODE_LOAD_LOCAL_5:
    case CODE_LOAD_LOCAL_6:
    case CODE_LOAD_LOCAL_7:
    case CODE_LOAD_LOCAL_8:
    case CODE_CONSTRUCT:
    case CODE_FOREIGN_CONSTRUCT:
    case CODE_FOREIGN_CLASS:
    case CODE_END_MODULE:
    case CODE_END_CLASS:
      return 0;

    case CODE_LOAD_LOCAL:
    case CODE_STORE_LOCAL:
    case CODE_LOAD_UPVALUE:
    case CODE_STORE_UPVALUE:
    case CODE_LOAD_FIELD_THIS:
    case CODE_STORE_FIELD_THIS:
    case CODE_LOAD_FIELD:
    case CODE_STORE_FIELD:
    case CODE_COPY:
    case CODE_CLASS:
      return 1;

    case CODE_CONSTANT:
    case CODE_LOAD_MODULE_VAR:
    case CODE_STORE_MODULE_VAR:
    case CODE_CALL_0:
    case CODE_CALL_1:
    case CODE_CALL_2:
    case CODE_CALL_3:
    case CODE_CALL_4:
    case CODE_CALL_5:
    case CODE_CALL_6:
    case CODE_CALL_7:
    case CODE_CALL_8:
    case CODE_CALL_9:
    case CODE_CALL_10:
    case CODE_CALL_11:
    case CODE_CALL_12:
    case CODE_CALL_13:
    case CODE_CALL_14:
    case CODE_CALL_15:
    case CODE_CALL_16:
    case CODE_ADD:
    case CODE_SUBTRACT:
    case CODE_MULTIPLY:
    case CODE_DIVIDE:
    case CODE_LESS:
    case CODE_GREATER:
    case CODE_LESS_EQUAL:
    case CODE_GREATER_EQUAL:
    case CODE_EQUAL:
    case CODE_NOT_EQUAL:
    case CODE_SUBSCRIPT:
    case CODE_ITERATE:
    case CODE_ITERATOR_VALUE:
    case CODE_JUMP:
    case CODE_LOOP:
    case CODE_JUMP_IF:
    case CODE_AND:
    case CODE_OR:
    case CODE_METHOD_INSTANCE:
    case CODE_METHOD_STATIC:
    case CODE_IMPORT_MODULE:
    case CODE_IMPORT_VARIABLE:
      return 2;

    case CODE_SUPER_0:
    case CODE_SUPER_1:
    case CODE_SUPER_2:
    case CODE_SUPER_3:
    case CODE_SUPER_4:
    case CODE_SUPER_5:
    case CODE_SUPER_6:
    case CODE_SUPER_7:
    case CODE_SUPER_8:
    case CODE_SUPER_9:
    case CODE_SUPER_10:
    case CODE_SUPER_11:
    case CODE_SUPER_12:
    case CODE_SUPER_13:
    case CODE_SUPER_14:
    case CODE_SUPER_15:
    case CODE_SUPER_16:
      return 4;

    case CODE_CLOSURE:
    {
      int constant = (bytecode[ip + 1] << 8) | bytecode[ip + 2];
      ObjFn* loadedFn = constants[constant].as<ObjFn>();

      // There are two bytes for the constant, then two for each upvalue.
      return 2 + (loadedFn->numUpvalues * 2);
    }
  }

  UNREACHABLE();
  return 0;
}

// Marks the beginning of a loop. Keeps track of the current instruction so we
// know what to loop back to at the end of the body.
static void startLoop(Compiler* compiler, Loop* loop)
{
  loop->enclosing = compiler->loop;
  loop->start = compiler->fn->code.count - 1;
  loop->scopeDepth = compiler->scopeDepth;
  compiler->loop = loop;
}

// Emits the [CODE_JUMP_IF] instruction used to test the loop condition and
// potentially exit the loop. Keeps track of the instruction so we can patch it
// later once we know where the end of the body is.
static void testExitLoop(Compiler* compiler)
{
  compiler->loop->exitJump = emitJump(compiler, CODE_JUMP_IF);
}

// Compiles the body of the loop and tracks its extent so that contained "break"
// statements can be handled correctly.
static void loopBody(Compiler* compiler)
{
  compiler->loop->body = compiler->fn->code.count;
  statement(compiler);
}

// Ends the current innermost loop. Patches up all jumps and breaks now that
// we know where the end of the loop is.
static void endLoop(Compiler* compiler)
{
  int loopOffset = compiler->fn->code.count - compiler->loop->start + 2;
  emitShortArg(compiler, CODE_LOOP, loopOffset);

  patchJump(compiler, compiler->loop->exitJump);

  // The forward jump over the loop body has reported an error for the same
  // problem, unless it is the condition that makes the difference.
  if (loopOffset >= MAX_JUMP && !compiler->parser->hasError)
  {
    error(compiler, "Too much code to jump over.");
  }

  // Find any break placeholder instructions (which will be CODE_END in the
  // bytecode) and replace them with real jumps.
  int i = compiler->loop->body;
  while (i < compiler->fn->code.count)
  {
    if (compiler->fn->code[i] == CODE_END)
    {
      compiler->fn->code[i] = CODE_JUMP;
      patchJump(compiler, i + 1);
      i += 3;
    }
    else
    {
      // Skip this instruction and its arguments.
      i += 1 + getByteCountForArguments(compiler->fn->code.data,
                               compiler->fn->constants.data, i);
    }
  }

  compiler->loop = compiler->loop->enclosing;
}

static void forStatement(Compiler* compiler)
{
  // A for statement like:
  //
  //     for (i in sequence.expression) {
  //       System.print(i)
  //     }
  //
  // Is compiled to bytecode almost as if the source looked like this:
  //
  //     {
  //       var seq_ = sequence.expression
  //       var iter_
  //       while (iter_ = seq_.iterate(iter_)) {
  //         var i = seq_.iteratorValue(iter_)
  //         System.print(i)
  //       }
  //     }
  //
  // It's not exactly this, because the synthetic variables `seq_` and `iter_`
  // actually get names that aren't valid Goldcrest identfiers, but that's the
  // basic idea.
  //
  // The important parts are:
  // - The sequence expression is only evaluated once.
  // - The .iterate() method is used to advance the iterator and determine if
  //   it should exit the loop.
  // - The .iteratorValue() method is used to get the value at the current
  //   iterator position.

  // Create a scope for the hidden local variables used for the iterator.
  pushScope(compiler);

  consume(compiler, TokenType::LeftParen, "Expect '(' after 'for'.");
  consume(compiler, TokenType::Name, "Expect for loop variable name.");

  // Remember the name of the loop variable.
  std::string_view name = compiler->parser->previous.text;

  consume(compiler, TokenType::In, "Expect 'in' after loop variable.");
  ignoreNewlines(compiler);

  // Evaluate the sequence expression and store it in a hidden local variable.
  // The space in the variable name ensures it won't collide with a user-defined
  // variable.
  expression(compiler);

  // Verify that there is space for the hidden local variables and the loop
  // variable: these are the three addLocal() calls in the following code.
  if (compiler->numLocals + 3 > MAX_LOCALS)
  {
    error(compiler, "Cannot declare more than {} variables in one scope. "
          "(Not enough space for for-loops internal variables)", MAX_LOCALS);
    return;
  }
  int seqSlot = addLocal(compiler, "seq ");

  // Create another hidden local for the iterator object.
  null(compiler, false);
  int iterSlot = addLocal(compiler, "iter ");

  consume(compiler, TokenType::RightParen, "Expect ')' after loop expression.");

  Loop loop;
  startLoop(compiler, &loop);

  // Advance the iterator by calling the ".iterate" method on the sequence.
  loadLocal(compiler, seqSlot);
  loadLocal(compiler, iterSlot);

  // Update and test the iterator.
  callMethod(compiler, 1, "iterate(_)");
  emitByteArg(compiler, CODE_STORE_LOCAL, iterSlot);
  testExitLoop(compiler);

  // Get the current value in the sequence by calling ".iteratorValue".
  loadLocal(compiler, seqSlot);
  loadLocal(compiler, iterSlot);
  callMethod(compiler, 1, "iteratorValue(_)");

  // Bind the loop variable in its own scope. This ensures we get a fresh
  // variable each iteration so that closures for it don't all see the same one.
  pushScope(compiler);
  addLocal(compiler, name);

  loopBody(compiler);

  // Loop variable.
  popScope(compiler);

  endLoop(compiler);

  // Hidden variables.
  popScope(compiler);
}

static void ifStatement(Compiler* compiler)
{
  // Compile the condition.
  consume(compiler, TokenType::LeftParen, "Expect '(' after 'if'.");
  expression(compiler);
  consume(compiler, TokenType::RightParen, "Expect ')' after if condition.");

  // Jump to the else branch if the condition is false.
  int ifJump = emitJump(compiler, CODE_JUMP_IF);

  // Compile the then branch.
  statement(compiler);

  // Compile the else branch if there is one.
  if (match(compiler, TokenType::Else))
  {
    // Jump over the else branch when the if branch is taken.
    int elseJump = emitJump(compiler, CODE_JUMP);
    patchJump(compiler, ifJump);

    statement(compiler);

    // Patch the jump over the else.
    patchJump(compiler, elseJump);
  }
  else
  {
    patchJump(compiler, ifJump);
  }
}

static void whileStatement(Compiler* compiler)
{
  Loop loop;
  startLoop(compiler, &loop);

  // Compile the condition.
  consume(compiler, TokenType::LeftParen, "Expect '(' after 'while'.");
  expression(compiler);
  consume(compiler, TokenType::RightParen, "Expect ')' after while condition.");

  testExitLoop(compiler);
  loopBody(compiler);
  endLoop(compiler);
}

// Compiles a simple statement. These can only appear at the top-level or
// within curly blocks. Simple statements exclude variable binding statements
// like "var" and "class" which are not allowed directly in places like the
// branches of an "if" statement.
//
// Unlike expressions, statements do not leave a value on the stack.
static void statement(Compiler* compiler)
{
  Nesting nesting(compiler);
  if (!nesting) return;

  if (match(compiler, TokenType::Break))
  {
    if (compiler->loop == nullptr)
    {
      error(compiler, "Cannot use 'break' outside of a loop.");
      return;
    }

    // Since we will be jumping out of the scope, make sure any locals in it
    // are discarded first.
    discardLocals(compiler, compiler->loop->scopeDepth + 1);

    // Emit a placeholder instruction for the jump to the end of the body. When
    // we're done compiling the loop body and know where the end is, we'll
    // replace these with `CODE_JUMP` instructions with appropriate offsets.
    // We use `CODE_END` here because that can't occur in the middle of
    // bytecode.
    emitJump(compiler, CODE_END);
  }
  else if (match(compiler, TokenType::Continue))
  {
    if (compiler->loop == nullptr)
    {
        error(compiler, "Cannot use 'continue' outside of a loop.");
        return;
    }

    // Since we will be jumping out of the scope, make sure any locals in it
    // are discarded first.
    discardLocals(compiler, compiler->loop->scopeDepth + 1);

    // emit a jump back to the top of the loop
    int loopOffset = compiler->fn->code.count - compiler->loop->start + 2;
    emitShortArg(compiler, CODE_LOOP, loopOffset);
  }
  else if (match(compiler, TokenType::For))
  {
    forStatement(compiler);
  }
  else if (match(compiler, TokenType::If))
  {
    ifStatement(compiler);
  }
  else if (match(compiler, TokenType::Return))
  {
    // Compile the return value.
    if (peek(compiler) == TokenType::Line)
    {
      // If there's no expression after return, initializers should
      // return 'this' and regular methods should return null
      Code result = compiler->isInitializer ? CODE_LOAD_LOCAL_0 : CODE_NULL;
      emitOp(compiler, result);
    }
    else
    {
      if (compiler->isInitializer)
      {
        error(compiler, "A constructor cannot return a value.");
      }

      expression(compiler);
    }

    emitOp(compiler, CODE_RETURN);
  }
  else if (match(compiler, TokenType::While))
  {
    whileStatement(compiler);
  }
  else if (match(compiler, TokenType::LeftBrace))
  {
    // Block statement.
    pushScope(compiler);
    if (finishBlock(compiler))
    {
      // Block was an expression, so discard it.
      emitOp(compiler, CODE_POP);
    }
    popScope(compiler);
  }
  else
  {
    // Expression statement.
    expression(compiler);
    emitOp(compiler, CODE_POP);
  }
}

// Creates a matching constructor method for an initializer with [signature]
// and [initializerSymbol].
//
// Construction is a two-stage process in Goldcrest that involves two separate
// methods. There is a static method that allocates a new instance of the class.
// It then invokes an initializer method on the new instance, forwarding all of
// the constructor arguments to it.
//
// The allocator method always has a fixed implementation:
//
//     CODE_CONSTRUCT - Replace the class in slot 0 with a new instance of it.
//     CODE_CALL      - Invoke the initializer on the new instance.
//
// This creates that method and calls the initializer with [initializerSymbol].
static void createConstructor(Compiler* compiler, const Signature& signature,
                              int initializerSymbol)
{
  Compiler methodCompiler(compiler->parser, compiler, true);

  // Allocate the instance.
  emitOp(&methodCompiler, compiler->enclosingClass->isForeign
       ? CODE_FOREIGN_CONSTRUCT : CODE_CONSTRUCT);

  // Run its initializer.
  int numArgs = std::min(signature.arity, MAX_PARAMETERS);
  emitShortArg(&methodCompiler, static_cast<Code>(CODE_CALL_0 + numArgs),
               initializerSymbol);

  // Return the instance.
  emitOp(&methodCompiler, CODE_RETURN);

  endCompiler(&methodCompiler, "");
}

// Loads the enclosing class onto the stack and then binds the function already
// on the stack as a method on that class.
static void defineMethod(Compiler* compiler, Variable classVariable,
                         bool isStatic, int methodSymbol)
{
  // Load the class. We have to do this for each method because we can't
  // keep the class on top of the stack. If there are static fields, they
  // will be locals above the initial variable slot for the class on the
  // stack. To skip past those, we just load the class each time right before
  // defining a method.
  loadVariable(compiler, classVariable);

  // Define the method.
  Code instruction = isStatic ? CODE_METHOD_STATIC : CODE_METHOD_INSTANCE;
  emitShortArg(compiler, instruction, methodSymbol);
}

// Declares a method in the enclosing class with [signature].
//
// Reports an error if a method with that signature is already declared.
// Returns the symbol for the method.
static int declareMethod(Compiler* compiler, const Signature& signature,
                         std::string_view name)
{
  int symbol = signatureSymbol(compiler, signature);

  // See if the class has already declared method with this signature.
  ClassInfo* classInfo = compiler->enclosingClass;
  IntBuffer& methods = classInfo->inStatic
      ? classInfo->staticMethods : classInfo->methods;
  if (std::ranges::contains(methods, symbol))
  {
    const char* staticPrefix = classInfo->inStatic ? "static " : "";
    error(compiler, "Class {} already defines a {}method '{}'.",
          classInfo->name->text(), staticPrefix, name);
  }

  methods.write(symbol);
  return symbol;
}

static Value consumeLiteral(Compiler* compiler, std::string_view message)
{
  if(match(compiler, TokenType::False))  return FALSE_VAL;
  if(match(compiler, TokenType::True))   return TRUE_VAL;
  if(match(compiler, TokenType::Number)) return compiler->parser->previous.value;
  if(match(compiler, TokenType::String)) return compiler->parser->previous.value;
  if(match(compiler, TokenType::Name))   return compiler->parser->previous.value;

  error(compiler, message);
  nextToken(compiler->parser);
  return NULL_VAL;
}

static bool matchAttribute(Compiler* compiler) {

  GoldcrestVM* vm = compiler->vm();

  if(match(compiler, TokenType::Hash))
  {
    compiler->numAttributes++;
    bool runtimeAccess = match(compiler, TokenType::Bang);
    if(match(compiler, TokenType::Name))
    {
      Value group = compiler->parser->previous.value;
      // Reading on moves the parser past the name, and may collect garbage.
      Root groupRoot(vm, group);
      TokenType ahead = peek(compiler);
      if(ahead == TokenType::Eq || ahead == TokenType::Line)
      {
        Value key = group;
        Value value = NULL_VAL;
        if(match(compiler, TokenType::Eq))
        {
          value = consumeLiteral(compiler, "Expect a Bool, Num, String or Identifier literal for an attribute value.");
        }
        if(runtimeAccess) addToAttributeGroup(compiler, NULL_VAL, key, value);
      }
      else if(match(compiler, TokenType::LeftParen))
      {
        ignoreNewlines(compiler);
        if(match(compiler, TokenType::RightParen))
        {
          error(compiler, "Expected attributes in group, group cannot be empty.");
        }
        else
        {
          while(peek(compiler) != TokenType::RightParen)
          {
            consume(compiler, TokenType::Name, "Expect name for attribute key.");
            Value key = compiler->parser->previous.value;
            Root keyRoot(vm, key);
            Value value = NULL_VAL;
            if(match(compiler, TokenType::Eq))
            {
              value = consumeLiteral(compiler, "Expect a Bool, Num, String or Identifier literal for an attribute value.");
            }
            if(runtimeAccess) addToAttributeGroup(compiler, group, key, value);
            ignoreNewlines(compiler);
            if(!match(compiler, TokenType::Comma)) break;
            ignoreNewlines(compiler);
          }

          ignoreNewlines(compiler);
          consume(compiler, TokenType::RightParen,
            "Expected ')' after grouped attributes.");
        }
      }
      else
      {
        error(compiler, "Expect an equal, newline or grouping after an attribute key.");
      }
    }
    else
    {
      error(compiler, "Expect an attribute definition after #.");
    }

    consumeLine(compiler, "Expect newline after attribute.");
    return true;
  }

  return false;
}

// Compiles a method definition inside a class body.
//
// Returns `true` if it compiled successfully, or `false` if the method couldn't
// be parsed.
static bool method(Compiler* compiler, Variable classVariable)
{
  // Parse any attributes before the method and store them
  while (matchAttribute(compiler)) {}

  // TODO: What about foreign constructors?
  bool isForeign = match(compiler, TokenType::Foreign);
  bool isStatic = match(compiler, TokenType::Static);
  compiler->enclosingClass->inStatic = isStatic;

  SignatureFn signatureFn = getRule(compiler->parser->current.type).method;
  nextToken(compiler->parser);

  if (signatureFn == nullptr)
  {
    error(compiler, "Expect method definition.");
    return false;
  }

  // Build the method signature.
  Signature signature = signatureFromToken(compiler, SignatureType::Getter);
  compiler->enclosingClass->signature = &signature;

  Compiler methodCompiler(compiler->parser, compiler, true);

  // Compile the method signature.
  signatureFn(&methodCompiler, &signature);

  methodCompiler.isInitializer = signature.type == SignatureType::Initializer;

  if (isStatic && signature.type == SignatureType::Initializer)
  {
    error(compiler, "A constructor cannot be static.");
  }

  // Include the full signature in debug messages in stack traces.
  SignatureText fullSignature(signature);

  // Copy any attributes the compiler collected into the enclosing class
  copyMethodAttributes(compiler, isForeign, isStatic, fullSignature);

  // Check for duplicate methods. Doesn't matter that it's already been
  // defined, error will discard bytecode anyway.
  // Check if the method table already contains this symbol
  int methodSymbol = declareMethod(compiler, signature, fullSignature);

  if (isForeign)
  {
    // Define a constant for the signature.
    emitConstant(compiler,
                 Value(ObjString::create(compiler->vm(), fullSignature)));

    // We don't need the function we started compiling in the parameter list.
  }
  else
  {
    consume(compiler, TokenType::LeftBrace, "Expect '{' to begin method body.");
    finishBody(&methodCompiler);
    endCompiler(&methodCompiler, fullSignature);
  }

  // Define the method. For a constructor, this defines the instance
  // initializer method.
  defineMethod(compiler, classVariable, isStatic, methodSymbol);

  if (signature.type == SignatureType::Initializer)
  {
    // Also define a matching constructor method on the metaclass.
    signature.type = SignatureType::Method;
    int constructorSymbol = signatureSymbol(compiler, signature);

    createConstructor(compiler, signature, methodSymbol);
    defineMethod(compiler, classVariable, true, constructorSymbol);
  }

  return true;
}

// Compiles a class definition. Assumes the "class" token has already been
// consumed (along with a possibly preceding "foreign" token).
static void classDefinition(Compiler* compiler, bool isForeign)
{
  // Create a variable to store the class in.
  Variable classVariable;
  classVariable.scope = compiler->scopeDepth == -1 ? Scope::Module : Scope::Local;
  classVariable.index = declareNamedVariable(compiler);

  // Create shared class name value
  Value classNameString(ObjString::create(compiler->vm(),
                                          compiler->parser->previous.text));

  // The constant below doesn't keep it alive if there is an equal one already.
  Root classNameRoot(compiler->vm(), classNameString);

  // Make a string constant for the name.
  emitConstant(compiler, classNameString);

  // Load the superclass (if there is one).
  if (match(compiler, TokenType::Is))
  {
    parsePrecedence(compiler, Precedence::Call);
  }
  else
  {
    // Implicitly inherit from Object.
    loadCoreVariable(compiler, "Object");
  }

  // Store a placeholder for the number of fields argument. We don't know the
  // count until we've compiled all the methods to see which fields are used.
  int numFieldsInstruction = -1;
  if (isForeign)
  {
    emitOp(compiler, CODE_FOREIGN_CLASS);
  }
  else
  {
    numFieldsInstruction = emitByteArg(compiler, CODE_CLASS, 255);
  }

  // Store it in its name.
  defineVariable(compiler, classVariable.index);

  // Push a local variable scope. Static fields in a class body are hoisted out
  // into local variables declared in this scope. Methods that use them will
  // have upvalues referencing them.
  pushScope(compiler);

  // Its symbol table for the fields will initially compile them to slots starting
  // at zero. When the method is bound to the class, the bytecode will be adjusted
  // by [goldcrestBindMethod] to take inherited fields into account.
  ClassInfo classInfo(compiler->vm(), classNameString.as<ObjString>(),
                      isForeign);
  compiler->enclosingClass = &classInfo;

  // Copy any existing attributes into the class. A method will allocate the map
  // for the methods if needed.
  if (compiler->attributes->count > 0)
  {
    classInfo.classAttributes = ObjMap::create(compiler->vm());
  }
  copyAttributes(compiler, classInfo.classAttributes);

  // Compile the method definitions.
  consume(compiler, TokenType::LeftBrace, "Expect '{' after class declaration.");
  matchLine(compiler);

  while (!match(compiler, TokenType::RightBrace))
  {
    if (!method(compiler, classVariable)) break;

    // Don't require a newline after the last definition.
    if (match(compiler, TokenType::RightBrace)) break;

    consumeLine(compiler, "Expect newline after definition in class.");
  }

  // If any attributes are present,
  // instantiate a ClassAttributes instance for the class
  // and send it over to CODE_END_CLASS
  bool hasAttr = classInfo.classAttributes != nullptr ||
                 classInfo.methodAttributes != nullptr;
  if(hasAttr) {
    emitClassAttributes(compiler, &classInfo);
    loadVariable(compiler, classVariable);
    // At the moment, we don't have other uses for CODE_END_CLASS,
    // so we put it inside this condition. Later, we can always
    // emit it and use it as needed.
    emitOp(compiler, CODE_END_CLASS);
  }

  // Update the class with the number of fields.
  if (!isForeign)
  {
    compiler->fn->code[numFieldsInstruction] =
        static_cast<uint8_t>(classInfo.fields.count);
  }

  compiler->enclosingClass = nullptr;
  popScope(compiler);
}

// Compiles an "import" statement.
//
// An import compiles to a series of instructions. Given:
//
//     import "foo" for Bar, Baz
//
// We compile a single IMPORT_MODULE "foo" instruction to load the module
// itself. When that finishes executing the imported module, it leaves the
// ObjModule in vm->lastModule. Then, for Bar and Baz, we:
//
// * Declare a variable in the current scope with that name.
// * Emit an IMPORT_VARIABLE instruction to load the variable's value from the
//   other module.
// * Compile the code to store that value in the variable in this scope.
static void import(Compiler* compiler)
{
  ignoreNewlines(compiler);
  consume(compiler, TokenType::String, "Expect a string after 'import'.");
  int moduleConstant = addConstant(compiler, compiler->parser->previous.value);

  // Load the module.
  emitShortArg(compiler, CODE_IMPORT_MODULE, moduleConstant);

  // Discard the unused result value from calling the module body's closure.
  emitOp(compiler, CODE_POP);

  // The for clause is optional.
  if (!match(compiler, TokenType::For)) return;

  // Compile the comma-separated list of variables to import.
  do
  {
    ignoreNewlines(compiler);

    consume(compiler, TokenType::Name, "Expect variable name.");

    // We need to hold onto the source variable,
    // in order to reference it in the import later
    Token sourceVariableToken = compiler->parser->previous;

    // Define a string constant for the original variable name.
    int sourceVariableConstant = addConstant(compiler,
          Value(ObjString::create(compiler->vm(), sourceVariableToken.text)));

    // Store the symbol we care about for the variable
    int slot = -1;
    if(match(compiler, TokenType::As))
    {
      //import "module" for Source as Dest
      //Use 'Dest' as the name by declaring a new variable for it.
      //This parses a name after the 'as' and defines it.
      slot = declareNamedVariable(compiler);
    }
    else
    {
      //import "module" for Source
      //Uses 'Source' as the name directly
      slot = declareVariable(compiler, &sourceVariableToken);
    }

    // Load the variable from the other module.
    emitShortArg(compiler, CODE_IMPORT_VARIABLE, sourceVariableConstant);

    // Store the result in the variable here.
    defineVariable(compiler, slot);
  } while (match(compiler, TokenType::Comma));
}

// Compiles a "var" variable definition statement.
static void variableDefinition(Compiler* compiler)
{
  // Grab its name, but don't declare it yet. A (local) variable shouldn't be
  // in scope in its own initializer.
  consume(compiler, TokenType::Name, "Expect variable name.");
  Token nameToken = compiler->parser->previous;

  // Compile the initializer.
  if (match(compiler, TokenType::Eq))
  {
    ignoreNewlines(compiler);
    expression(compiler);
  }
  else
  {
    // Default initialize it to null.
    null(compiler, false);
  }

  // Now put it in scope.
  int symbol = declareVariable(compiler, &nameToken);
  defineVariable(compiler, symbol);
}

// Compiles a "definition". These are the statements that bind new variables.
// They can only appear at the top level of a block and are prohibited in places
// like the non-curly body of an if or while.
static void definition(Compiler* compiler)
{
  while (matchAttribute(compiler)) {}

  if (match(compiler, TokenType::Class))
  {
    classDefinition(compiler, false);
    return;
  }
  else if (match(compiler, TokenType::Foreign))
  {
    consume(compiler, TokenType::Class, "Expect 'class' after 'foreign'.");
    classDefinition(compiler, true);
    return;
  }

  disallowAttributes(compiler);

  if (match(compiler, TokenType::Import))
  {
    import(compiler);
  }
  else if (match(compiler, TokenType::Var))
  {
    variableDefinition(compiler);
  }
  else
  {
    statement(compiler);
  }
}

ObjFn* goldcrestCompile(GoldcrestVM* vm, ObjModule* module, const char* source,
                      bool isExpression, bool printErrors)
{
  // Skip the UTF-8 BOM if there is one.
  if (strncmp(source, "\xEF\xBB\xBF", 3) == 0) source += 3;

  Parser parser(vm, module, source, printErrors);

  int numExistingVariables = module->variables.count;

  // From here on the VM knows about the compiler, and through it keeps the
  // values of the parser's tokens alive.
  Compiler compiler(&parser, nullptr, false);

  // Read the first token into next
  nextToken(&parser);
  // Copy next -> current
  nextToken(&parser);

  ignoreNewlines(&compiler);

  if (isExpression)
  {
    expression(&compiler);
    consume(&compiler, TokenType::Eof, "Expect end of expression.");
  }
  else
  {
    while (!match(&compiler, TokenType::Eof))
    {
      definition(&compiler);

      // If there is no newline, it must be the end of file on the same line.
      if (!matchLine(&compiler))
      {
        consume(&compiler, TokenType::Eof, "Expect end of file.");
        break;
      }
    }

    emitOp(&compiler, CODE_END_MODULE);
  }

  emitOp(&compiler, CODE_RETURN);

  // See if there are any implicitly declared module-level variables that never
  // got an explicit definition. They will have values that are numbers
  // indicating the line where the variable was first used.
  for (int i = numExistingVariables; i < module->variables.count; i++)
  {
    if (module->variables[i].isNum())
    {
      // Synthesize a token for the original use site.
      parser.previous.type = TokenType::Name;
      parser.previous.text = module->variableNames[i]->text();
      parser.previous.line = static_cast<int>(module->variables[i].asNum());

      std::string_view local;
      for (const NearLocal& near : parser.nearLocals)
      {
        if (near.symbol == i) local = near.name;
      }
      error(&compiler, "Variable is used but not defined.{}",
            goldcrestVariableHint(vm, module, parser.previous.text, local,
                                numExistingVariables).text());
    }
  }

  return endCompiler(&compiler, "(script)");
}

void goldcrestBindMethodCode(ObjClass* classObj, ObjFn* fn)
{
  int ip = 0;
  for (;;)
  {
    Code instruction = static_cast<Code>(fn->code[ip]);
    switch (instruction)
    {
      case CODE_LOAD_FIELD:
      case CODE_STORE_FIELD:
      case CODE_LOAD_FIELD_THIS:
      case CODE_STORE_FIELD_THIS:
        // Shift this class's fields down past the inherited ones. We don't
        // check for overflow here because we'll see if the number of fields
        // overflows when the subclass is created.
        fn->code[ip + 1] += classObj->superclass->numFields;
        break;

      case CODE_SUPER_0:
      case CODE_SUPER_1:
      case CODE_SUPER_2:
      case CODE_SUPER_3:
      case CODE_SUPER_4:
      case CODE_SUPER_5:
      case CODE_SUPER_6:
      case CODE_SUPER_7:
      case CODE_SUPER_8:
      case CODE_SUPER_9:
      case CODE_SUPER_10:
      case CODE_SUPER_11:
      case CODE_SUPER_12:
      case CODE_SUPER_13:
      case CODE_SUPER_14:
      case CODE_SUPER_15:
      case CODE_SUPER_16:
      {
        // Fill in the constant slot with a reference to the superclass.
        int constant = (fn->code[ip + 3] << 8) | fn->code[ip + 4];
        fn->constants[constant] = Value(classObj->superclass);
        break;
      }

      case CODE_CLOSURE:
      {
        // Bind the nested closure too.
        int constant = (fn->code[ip + 1] << 8) | fn->code[ip + 2];
        goldcrestBindMethodCode(classObj, fn->constants[constant].as<ObjFn>());
        break;
      }

      case CODE_END:
        return;

      default:
        // Other instructions are unaffected, so just skip over them.
        break;
    }
    ip += 1 + getByteCountForArguments(fn->code.data, fn->constants.data, ip);
  }
}

void goldcrestMarkCompiler(GoldcrestVM* vm, Compiler* compiler)
{
  vm->mark(compiler->parser->current.value);
  vm->mark(compiler->parser->previous.value);
  vm->mark(compiler->parser->next.value);

  // Walk up the parent chain to mark the outer compilers too. The VM only
  // tracks the innermost one.
  do
  {
    vm->mark(compiler->fn);
    vm->mark(compiler->constants);
    vm->mark(compiler->attributes);

    if (compiler->enclosingClass != nullptr)
    {
      const ClassInfo& classInfo = *compiler->enclosingClass;
      classInfo.fields.mark();
      vm->mark(classInfo.methodAttributes);
      vm->mark(classInfo.classAttributes);
    }

    compiler = compiler->parent;
  }
  while (compiler != nullptr);
}

// Helpers for Attributes

// Throw an error if any attributes were found preceding,
// and clear the attributes so the error doesn't keep happening.
static void disallowAttributes(Compiler* compiler)
{
  if (compiler->numAttributes > 0)
  {
    error(compiler, "Attributes can only specified before a class or a method");
    compiler->attributes->clear();
    compiler->numAttributes = 0;
  }
}

// Add an attribute to a given group in the compiler attribues map
static void addToAttributeGroup(Compiler* compiler,
                                Value group, Value key, Value value)
{
  GoldcrestVM* vm = compiler->vm();

  Root groupRoot(vm, group);
  Root keyRoot(vm, key);
  Root valueRoot(vm, value);

  Value groupMapValue = compiler->attributes->get(group);
  if(groupMapValue.isUndefined())
  {
    groupMapValue = Value(ObjMap::create(vm));
    Root groupMapValueRoot(vm, groupMapValue);
    compiler->attributes->set(group, groupMapValue);
  }

  //we store them as a map per so we can maintain duplicate keys
  //group = { key:[value, ...], }
  ObjMap* groupMap = groupMapValue.as<ObjMap>();

  //var keyItems = group[key]
  //if(!keyItems) keyItems = group[key] = []
  Value keyItemsValue = groupMap->get(key);
  if(keyItemsValue.isUndefined())
  {
    keyItemsValue = Value(ObjList::create(vm));
    Root keyItemsValueRoot(vm, keyItemsValue);
    groupMap->set(key, keyItemsValue);
  }

  //keyItems.add(value)
  ObjList* keyItems = keyItemsValue.as<ObjList>();
  keyItems->elements.write(value);

}

// Emit the attributes in the give map onto the stack
static void emitAttributes(Compiler* compiler, ObjMap* attributes)
{
  // Instantiate a new map for the attributes
  loadCoreVariable(compiler, "Map");
  callMethod(compiler, 0, "new()");

  // The attributes are stored as group = { key:[value, value, ...] }
  // so our first level is the group map
  for(uint32_t groupIdx = 0; groupIdx < attributes->used; groupIdx++)
  {
    const MapEntry& groupEntry = attributes->entries[groupIdx];
    if(groupEntry.key.isUndefined()) continue;
    //group key
    emitConstant(compiler, groupEntry.key);

    //group value is gonna be a map
    loadCoreVariable(compiler, "Map");
    callMethod(compiler, 0, "new()");

    ObjMap* groupItems = groupEntry.value.as<ObjMap>();
    for(uint32_t itemIdx = 0; itemIdx < groupItems->used; itemIdx++)
    {
      const MapEntry& itemEntry = groupItems->entries[itemIdx];
      if(itemEntry.key.isUndefined()) continue;

      emitConstant(compiler, itemEntry.key);
      // Attribute key value, key = []
      loadCoreVariable(compiler, "List");
      callMethod(compiler, 0, "new()");
      // Add the items to the key list
      ObjList* items = itemEntry.value.as<ObjList>();
      for(int itemIdx = 0; itemIdx < items->elements.count; ++itemIdx)
      {
        emitConstant(compiler, items->elements[itemIdx]);
        callMethod(compiler, 1, "addCore_(_)");
      }
      // Add the list to the map
      callMethod(compiler, 2, "addCore_(_,_)");
    }

    // Add the key/value to the map
    callMethod(compiler, 2, "addCore_(_,_)");
  }

}

// Methods are stored as method <-> attributes, so we have to have
// an indirection to resolve for methods
static void emitAttributeMethods(Compiler* compiler, ObjMap* attributes)
{
    // Instantiate a new map for the attributes
  loadCoreVariable(compiler, "Map");
  callMethod(compiler, 0, "new()");

  for(uint32_t methodIdx = 0; methodIdx < attributes->used; methodIdx++)
  {
    const MapEntry& methodEntry = attributes->entries[methodIdx];
    if(methodEntry.key.isUndefined()) continue;
    emitConstant(compiler, methodEntry.key);
    ObjMap* attributeMap = methodEntry.value.as<ObjMap>();
    emitAttributes(compiler, attributeMap);
    callMethod(compiler, 2, "addCore_(_,_)");
  }
}

// Emit the final ClassAttributes that exists at runtime
static void emitClassAttributes(Compiler* compiler, ClassInfo* classInfo)
{
  loadCoreVariable(compiler, "ClassAttributes");

  classInfo->classAttributes
    ? emitAttributes(compiler, classInfo->classAttributes)
    : null(compiler, false);

  classInfo->methodAttributes
    ? emitAttributeMethods(compiler, classInfo->methodAttributes)
    : null(compiler, false);

  callMethod(compiler, 2, "new(_,_)");
}

// Copy the current attributes stored in the compiler into a destination map
// This also resets the counter, since the intent is to consume the attributes
static void copyAttributes(Compiler* compiler, ObjMap* into)
{
  compiler->numAttributes = 0;

  if(compiler->attributes->count == 0) return;
  if(into == nullptr) return;

  // Note we copy the actual values as is since we'll take ownership
  // and clear the original map
  for(uint32_t attrIdx = 0; attrIdx < compiler->attributes->used; attrIdx++)
  {
    const MapEntry& attrEntry = compiler->attributes->entries[attrIdx];
    if(attrEntry.key.isUndefined()) continue;
    into->set(attrEntry.key, attrEntry.value);
  }

  compiler->attributes->clear();
}

// Copy the current attributes stored in the compiler into the method specific
// attributes for the current enclosingClass.
// This also resets the counter, since the intent is to consume the attributes
static void copyMethodAttributes(Compiler* compiler, bool isForeign,
                                 bool isStatic, std::string_view fullSignature)
{
  compiler->numAttributes = 0;

  if(compiler->attributes->count == 0) return;

  GoldcrestVM* vm = compiler->vm();

  // Make a map for this method to copy into
  ObjMap* methodAttr = ObjMap::create(vm);
  Root methodAttrRoot(vm, methodAttr);
  copyAttributes(compiler, methodAttr);

  if(compiler->enclosingClass->methodAttributes == nullptr) {
    compiler->enclosingClass->methodAttributes = ObjMap::create(vm);
  }

  // Store the method attributes in the class map, by the name of the method
  // with 'foreign static ' in front as needed.
  Value key(ObjString::concatenate(vm, {isForeign ? "foreign " : "",
                                        isStatic ? "static " : "",
                                        fullSignature}));
  Root keyRoot(vm, key);
  compiler->enclosingClass->methodAttributes->set(key, Value(methodAttr));
}
