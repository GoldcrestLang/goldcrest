#pragma once
#ifndef GOLDCREST_TEST_H
#define GOLDCREST_TEST_H

#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include "goldcrest.hpp"

// Exit codes used by the goldcrest binaries, following the BSD standard
//
// The interpreter was used with an incorrect number of arguments
#define GOLDCREST_EX_USAGE 64

// Compilation error
#define GOLDCREST_EX_DATAERR 65

// Runtime error
#define GOLDCREST_EX_SOFTWARE 70

// Cannot open input file
#define GOLDCREST_EX_NOINPUT 66

// I/O Error
#define GOLDCREST_EX_IOERR 74

// The maximum number of components in a path. We can't normalize a path that
// contains more than this number of parts. The number here assumes a max path
// length of 4096, which is common on Linux, and then assumes each component is
// at least two characters, "/", and a single-letter directory name.
#define MAX_COMPONENTS 2048

struct Slice {
  const char* start;
  const char* end;
};

// Categorizes what form a path is.
enum PathType
{
  // An absolute path, starting with "/" on POSIX systems, a drive letter on
  // Windows, etc.
  PATH_TYPE_ABSOLUTE,

  // An explicitly relative path, starting with "./" or "../".
  PATH_TYPE_RELATIVE,

  // A path that has no leading prefix, like "foo/bar".
  PATH_TYPE_SIMPLE,
};


struct Path
{
  // Dynamically allocated array of characters.
  char* chars;

  // The number of characters currently in use in [chars], not including the
  // null terminator.
  size_t length;

  // Size of the allocated [chars] buffer.
  size_t capacity;
};

//path helpers
  void ensureCapacity(Path* path, size_t capacity);
  void appendSlice(Path* path, Slice slice);
  void pathAppendString(Path* path, const char* string);
  void pathFree(Path* path);
  void pathDirName(Path* path);
  void pathRemoveExtension(Path* path);
  void pathAppendChar(Path* path, char c);
  void pathJoin(Path* path, const char* string);
  void pathNormalize(Path* path);
  PathType pathType(const char* path);
//file helpers
  char* readFile(const char* path);
  std::optional<std::string> readModule(std::string_view module);
//vm helpers
  void writeText(std::string_view text);
  void reportError(const goldcrest::Error& error);
  std::string resolveModule(std::string_view importer, std::string_view module);
//main helpers
  bool isModuleAnAPITest(const char* module);
  goldcrest::Result runFile(goldcrest::Vm& vm, const char* path);
  int handle_args(int argc, const char* argv[]);

#endif //GOLDCREST_TEST_H
