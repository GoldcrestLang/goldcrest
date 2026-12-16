#ifndef wren_opt_random_h
#define wren_opt_random_h

#include "wren_common.h"
#include "wren.hpp"

#if WREN_OPT_RANDOM

const char* wrenRandomSource();
wren::ForeignClass wrenRandomForeignClass();
wren::ForeignMethod wrenRandomForeignMethod(std::string_view signature);

#endif

#endif
