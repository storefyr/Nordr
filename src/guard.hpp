// ============================================================================
//  Nordr — guard.hpp: proces-håndtering der aldrig fryser parent-processen:
//  runGuarded kører arbejde i en isoleret child med timeout (pipe-resultat);
//  ved timeout dræbes child med SIGKILL og høstes — ingen zombier, ingen blok.
// ============================================================================
#pragma once

#include <functional>
#include <string>
#include <sys/types.h>

namespace nordr::detail {

// Kør work(fd) i en child; parent læser resultat fra pipe indtil EOF eller
// timeout. Returnerer true hvis child svarede i tide (result = pipe-indhold).
bool runGuarded(const std::function<void(int)>& work, int timeoutMs, std::string& result);

// Høst child uden at blokere: WNOHANG-poll indtil timeoutMs.
bool reapChildNoBlock(pid_t pid, int timeoutMs);

// Dræb child (SIGKILL) og høst den — efter SIGKILL dør processen garanteret
// (undtagen patologisk D-state), så ingen zombie efterlades.
void reapChildKill(pid_t pid, int timeoutMs);

// Åbn path i en ISOLERET child og overfør fd til parent via SCM_RIGHTS.
// Returnerer fd >= 0 ved succes, -1 ved fejl/timeout — et hængt open()
// (kernel-hang) kan aldrig fryse parent-processen.
int openGuarded(const char* path, int flags, int timeoutMs);

}  // namespace nordr::detail
