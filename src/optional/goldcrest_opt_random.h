#ifndef goldcrest_opt_random_h
#define goldcrest_opt_random_h

#include "goldcrest_common.h"
#include "goldcrest.hpp"

#if GOLDCREST_OPT_RANDOM

const char* goldcrestRandomSource();
goldcrest::ForeignClass goldcrestRandomForeignClass();
goldcrest::ForeignMethod goldcrestRandomForeignMethod(std::string_view signature);

#endif

#endif
