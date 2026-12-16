#include "wren.hpp"

wren::ForeignClass resetStackAfterForeignConstructBindClass(
    std::string_view className);
int resetStackAfterForeignConstructRunTests(wren::Vm& vm);