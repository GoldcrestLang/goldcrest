#ifndef wren_opt_meta_h
#define wren_opt_meta_h

#include "wren_common.h"
#include "wren.hpp"

// This module defines the Meta class and its associated methods.
#if WREN_OPT_META

const char* wrenMetaSource();
wren::ForeignMethod wrenMetaForeignMethod(std::string_view signature);

#endif

#endif
