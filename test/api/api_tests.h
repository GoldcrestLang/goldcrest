#pragma once
#ifndef GOLDCREST_API_TESTS_H
#define GOLDCREST_API_TESTS_H

#include <cstdio>
#include <cstring>
#include <string_view>

#include "goldcrest.hpp"

#include "benchmark.h"
#include "call.h"
#include "call_calls_foreign.h"
#include "call_goldcrest_call_root.h"
#include "error.h"
#include "get_variable.h"
#include "foreign_class.h"
#include "handle.h"
#include "lists.h"
#include "maps.h"
#include "new_vm.h"
#include "reset_stack_after_call_abort.h"
#include "reset_stack_after_foreign_construct.h"
#include "resolution.h"
#include "slots.h"
#include "user_data.h"

int APITest_Run(goldcrest::Vm& vm, const char* inTestName);

goldcrest::ForeignMethod APITest_bindForeignMethod(
    std::string_view module, std::string_view className,
    bool isStatic, std::string_view signature);

goldcrest::ForeignClass APITest_bindForeignClass(
    std::string_view module, std::string_view className);


#endif //GOLDCREST_API_TESTS_H