#include "wren.hpp"

WrenForeignMethodFn foreignClassBindMethod(const char* signature);
void foreignClassBindClass(
    const char* className, WrenForeignClassMethods* methods);
