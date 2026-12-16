#include "goldcrest_hints.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <span>

#include "goldcrest.hpp"
#include "goldcrest_vm.h"

// A longer name is never taken for a misspelled one.
static constexpr size_t MAX_NAME = 40;

static bool isPrivate(std::string_view name) { return name.ends_with('_'); }

static bool isLetter(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

static char lower(char c)
{
  return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

// The number of letters to change, add, remove or swap with the next one to get
// from [a] to [b]. Both must be no longer than MAX_NAME.
static int editDistance(std::string_view a, std::string_view b)
{
  // The last three rows of the table of distances between the beginnings of [a]
  // and of [b].
  std::array<std::array<int, MAX_NAME + 1>, 3> rows;
  for (size_t j = 0; j <= b.size(); j++) rows[0][j] = static_cast<int>(j);

  for (size_t i = 1; i <= a.size(); i++)
  {
    auto& row = rows[i % 3];
    const auto& above = rows[(i + 2) % 3];
    const auto& twoAbove = rows[(i + 1) % 3];

    row[0] = static_cast<int>(i);
    for (size_t j = 1; j <= b.size(); j++)
    {
      char x = lower(a[i - 1]);
      char y = lower(b[j - 1]);
      row[j] = std::min({above[j] + 1, row[j - 1] + 1,
                         above[j - 1] + (x == y ? 0 : 1)});

      if (i > 1 && j > 1 && x == lower(b[j - 2]) && y == lower(a[i - 2]))
      {
        row[j] = std::min(row[j], twoAbove[j - 2] + 1);
      }
    }
  }

  return rows[a.size() % 3][b.size()];
}

NearestName::NearestName(std::string_view wanted)
  : wanted_(wanted),
    maxDistance_(std::min(static_cast<int>(wanted.size()) / 3, 3)) {}

void NearestName::offer(std::string_view name, int penalty)
{
  if (name.empty() || name == wanted_) return;
  if (isPrivate(name) && !isPrivate(wanted_)) return;
  if (name.size() > MAX_NAME || wanted_.size() > MAX_NAME) return;

  int distance = editDistance(wanted_, name);
  if (distance > maxDistance_) return;
  if (distance > distance_) return;
  if (distance == distance_ && penalty >= penalty_) return;

  best_ = name;
  distance_ = distance;
  penalty_ = penalty;
}

void NearestName::offerVariable(std::string_view name)
{
  if (goldcrestIsLocalName(name) && !goldcrestIsLocalName(wanted_)) return;
  offer(name);
}

std::string_view goldcrest::nearest(std::string_view name,
                                  std::span<const std::string_view> names)
{
  NearestName nearest(name);
  for (std::string_view other : names) nearest.offer(other);
  return nearest.name();
}

// A signature without what makes it a call, a setter or a subscript: "a" of
// "a(_,_)" and of "a=(_)", "[" of "[_]=(_)".
static std::string_view nameOf(std::string_view signature)
{
  if (signature.starts_with('[')) return signature.substr(0, 1);

  std::string_view name = signature.substr(0, signature.find('('));
  if (!name.empty() && isLetter(name[0]) && name.ends_with('='))
  {
    name.remove_suffix(1);
  }
  return name;
}

static int arityOf(std::string_view signature)
{
  std::string_view parameters = signature.substr(nameOf(signature).size());
  return static_cast<int>(std::ranges::count(parameters, '_'));
}

static bool hasMethod(const ObjClass* classObj, int symbol)
{
  return symbol >= 0 && symbol < classObj->methods.count &&
      classObj->methods[symbol].type != MethodType::None;
}

// Whether the running function calls a method on "this", which it does for a
// lowercase name that is not a local variable.
static bool isThis(const CallFrame& frame, Value value)
{
  if (frame.stackStart[0].isSame(value)) return true;

  // In a function inside a method, "this" is a variable from outside.
  const ObjClosure* closure = frame.closure;
  for (int i = 0; i < closure->fn->numUpvalues; i++)
  {
    if (closure->upvalues[i]->value->isSame(value)) return true;
  }
  return false;
}

Hint goldcrestMethodHint(GoldcrestVM* vm, ObjClass* classObj, Value receiver,
                       std::string_view signature)
{
  // What is wrong then is where the null came from.
  if (receiver.isNull()) return {};

  int symbol = vm->methodNames.find(signature);
  std::string_view name = nameOf(signature);

  // A function was expected, and no method called almost "call" makes it one.
  if (name == "call") return Hint(" It is not a function.");

  // A method of the class, called on an instance, or the other way around.
  if (receiver.is<ObjClass>() && classObj == receiver.as<ObjClass>()->classObj)
  {
    ObjClass* instanceClass = receiver.as<ObjClass>();
    if (hasMethod(instanceClass, symbol))
    {
      return Hint(" Instances of {} do.", instanceClass->name->text());
    }
  }
  else if (hasMethod(classObj->classObj, symbol))
  {
    return Hint(" The class {} does.", classObj->name->text());
  }

  // A variable of the module that the method does not see.
  const CallFrame& frame = vm->fiber->topFrame();
  const ObjModule* module = frame.closure->fn->module;
  std::string_view rest = signature.substr(name.size());
  if (goldcrestIsLocalName(name) && (rest.empty() || rest == "=(_)") &&
      module->variableNames.find(name) != -1 &&
      isThis(frame, receiver))
  {
    return Hint(" Methods see a variable of the module only if its name is "
                "capitalized: '{}' is not.", name);
  }

  // The same name with other parameters, or else one like it.
  std::array<std::string_view, 4> same;
  size_t numSame = 0;
  NearestName nearest(name);
  std::string_view nearestSignature;
  bool isWord = isLetter(name.empty() ? '\0' : name[0]);

  for (int i = 0; i < classObj->methods.count; i++)
  {
    if (!hasMethod(classObj, i)) continue;

    std::string_view other = vm->methodNames[i]->text();
    std::string_view otherName = nameOf(other);
    if (otherName == name)
    {
      if (numSame < same.size()) same[numSame] = other;
      numSame++;
    }
    else if (isWord)
    {
      std::string_view before = nearest.name();
      nearest.offer(otherName, std::abs(arityOf(other) - arityOf(signature)));
      if (nearest.name().data() != before.data()) nearestSignature = other;
    }
  }

  if (numSame > 0)
  {
    Hint hint(" There is");
    std::span found(same.data(), std::min(numSame, same.size()));
    std::ranges::sort(found, {}, &std::string_view::size);
    bool isCut = numSame > same.size();
    for (size_t i = 0; i < found.size(); i++)
    {
      bool isLast = i == found.size() - 1 && !isCut;
      hint.append("{} '{}'", i == 0 ? "" : isLast ? " and" : ",", found[i]);
    }
    hint.append("{}.", isCut ? " and more" : "");
    return hint;
  }

  if (!nearestSignature.empty())
  {
    return Hint(" Did you mean '{}'?", nearestSignature);
  }
  return {};
}

// The module that defines [classObj], if it is one of its variables called
// [name]. Other modules have the class too, when they import it.
static ObjModule* definingModule(const ObjClass* classObj, std::string_view name)
{
  for (const ObjClass* methods : {classObj, static_cast<const ObjClass*>(classObj->classObj)})
  {
    for (const Method& method : methods->methods)
    {
      if (method.type != MethodType::Block) continue;

      // An inherited method is from where the superclass is.
      ObjModule* module = method.as.closure->fn->module;
      int symbol = module->variableNames.find(name);
      if (symbol == -1) continue;

      Value value = module->variables[symbol];
      if (value.is<ObjClass>() && value.as<ObjClass>() == classObj) return module;
    }
  }
  return nullptr;
}

Hint goldcrestVariableHint(GoldcrestVM* vm, ObjModule* module,
                         std::string_view name, std::string_view local,
                         int numExisting)
{
  // A class that another module has.
  const ObjMap* modules = vm->modules;
  for (uint32_t i = 0; i < modules->used; i++)
  {
    const MapEntry& entry = modules->entries[i];
    if (entry.key.isUndefined()) continue;

    const ObjModule* other = entry.value.as<ObjModule>();
    int symbol = other->variableNames.find(name);
    if (symbol == -1 || !other->variables[symbol].is<ObjClass>()) continue;

    const ObjModule* owner =
        definingModule(other->variables[symbol].as<ObjClass>(), name);
    if (owner == nullptr || owner == module || owner->name == nullptr) continue;

    return Hint(" Did you forget to import it from \"{}\"?", owner->name->text());
  }

  NearestName nearest(name);
  nearest.offerVariable(local);
  for (int i = 0; i < module->variables.count; i++)
  {
    if (i >= numExisting && module->variables[i].isNum()) continue;
    nearest.offerVariable(module->variableNames[i]->text());
  }

  if (nearest.name().empty()) return {};
  return Hint(" Did you mean '{}'?", nearest.name());
}
