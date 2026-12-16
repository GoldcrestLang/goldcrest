#ifndef goldcrest_opt_meta_h
#define goldcrest_opt_meta_h

#include "goldcrest_common.h"
#include "goldcrest.hpp"

// This module defines the Meta class and its associated methods.
#if GOLDCREST_OPT_META

const char* goldcrestMetaSource();
goldcrest::ForeignMethod goldcrestMetaForeignMethod(std::string_view signature);

#endif

#endif
