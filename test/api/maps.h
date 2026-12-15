#include "wren.hpp"

WrenForeignMethodFn mapsBindMethod(const char* signature);
void mapBindClass(
    const char* className, WrenForeignClassMethods* methods);
