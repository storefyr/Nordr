// ============================================================================
//  Nordr — sensord.cpp: sensord over system-D-Bus.
//
//  To tilstande, begge i en isoleret child-proces der skriver på et pipe:
//    - scan:  enumererer systembussen (ListNames), sensor-tjenester, manager-
//             objektet, ALLE sensor-noder og deres Introspect-XML, samt
//             Properties.GetAll på magnetometer/compas-noder — hele rapporten
//             som tekst.
//    - live:  finder sensor-noden (match på navn), loadPlugin/requestSensor,
//             start, lytter på data-signalet OG poller data-properties ved
//             50 Hz som fallback (så signaler der ikke kan parses aldrig kan
//             fryse strømmen); skriver rå prøver "t x y z" på pipe'et.
//
//  libdbus-1.so.3 dlopen'es ved køretid. Interface/metode/signal-navne
//  opdages ved Introspect, så små sensord-versionsforskelle håndteres uden
//  kodeændring.
// ============================================================================
#include "sensord.hpp"

#include <cerrno>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common.hpp"
#include "guard.hpp"

namespace nordr {
namespace {

const char* g_childTag = "";

void clog(const char* level, const std::string& msg) {
    if (g_childTag[0])
        std::fprintf(stderr, "[sensord-child:%s][%s] %s\n", g_childTag, level, msg.c_str());
    else
        std::fprintf(stderr, "[sensord-child][%s] %s\n", level, msg.c_str());
    std::fflush(stderr);
}

// --- minimale libdbus-ABI-deklarationer (ABI-stabile i årtier) -------------
typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;

struct DBusError {
    const char* name;
    const char* message;
    unsigned int dummy1 : 1;
    unsigned int dummy2 : 1;
    unsigned int dummy3 : 1;
    unsigned int dummy4 : 1;
    unsigned int dummy5 : 1;
    void* padding1;
};

struct DBusMessageIter {
    void* dummy1;
    void* dummy2;
    unsigned int dummy3;
    int dummy4, dummy5, dummy6, dummy7, dummy8, dummy9, dummy10, dummy11;
    int pad1;
    void* pad2;
    void* pad3;
};

constexpr int kBusSystem = 1;  // DBUS_BUS_SYSTEM
constexpr int kMsgSignal = 4;
constexpr int kTypeDouble = 'd';
constexpr int kTypeInt32 = 'i';
constexpr int kTypeUInt32 = 'u';
constexpr int kTypeInt64 = 'x';
constexpr int kTypeUInt64 = 't';
constexpr int kTypeBoolean = 'b';
constexpr int kTypeString = 's';
constexpr int kTypeArray = 'a';
constexpr int kTypeVariant = 'v';
constexpr int kTypeStruct = 'r';

typedef void (*FnErrorInit)(DBusError*);
typedef int (*FnErrorIsSet)(const DBusError*);
typedef void (*FnErrorFree)(DBusError*);
typedef DBusConnection* (*FnBusGet)(int, DBusError*);
typedef void (*FnSetExitOnDisconnect)(DBusConnection*, int);
typedef DBusMessage* (*FnNewMethodCall)(const char*, const char*, const char*, const char*);
typedef void (*FnMsgUnref)(DBusMessage*);
typedef int (*FnIterInitAppend)(DBusMessage*, DBusMessageIter*);
typedef int (*FnIterAppendBasic)(DBusMessageIter*, int, const void*);
typedef DBusMessage* (*FnSendReplyBlock)(DBusConnection*, DBusMessage*, int, DBusError*);
typedef int (*FnMsgIterInit)(DBusMessage*, DBusMessageIter*);
typedef int (*FnIterArgType)(DBusMessageIter*);
typedef void (*FnIterGetBasic)(DBusMessageIter*, void*);
typedef int (*FnIterNext)(DBusMessageIter*);
typedef void (*FnIterRecurse)(DBusMessageIter*, DBusMessageIter*);
typedef int (*FnMsgType)(DBusMessage*);
typedef const char* (*FnMsgMember)(DBusMessage*);
typedef void (*FnBusAddMatch)(DBusConnection*, const char*, DBusError*);
typedef unsigned int (*FnAddFilter)(DBusConnection*, void*, void*, void*);
typedef int (*FnReadWriteDispatch)(DBusConnection*, int);
typedef void (*FnConnUnref)(DBusConnection*);

struct DbusApi {
    FnErrorInit error_init = nullptr;
    FnErrorIsSet error_is_set = nullptr;
    FnErrorFree error_free = nullptr;
    FnBusGet bus_get = nullptr;
    FnSetExitOnDisconnect set_exit_on_disconnect = nullptr;
    FnNewMethodCall new_method_call = nullptr;
    FnMsgUnref msg_unref = nullptr;
    FnIterInitAppend iter_init_append = nullptr;
    FnIterAppendBasic iter_append_basic = nullptr;
    FnSendReplyBlock send_reply_block = nullptr;
    FnMsgIterInit msg_iter_init = nullptr;
    FnIterArgType iter_arg_type = nullptr;
    FnIterGetBasic iter_get_basic = nullptr;
    FnIterNext iter_next = nullptr;
    FnIterRecurse iter_recurse = nullptr;
    FnMsgType msg_type = nullptr;
    FnMsgMember msg_member = nullptr;
    FnBusAddMatch bus_add_match = nullptr;
    FnAddFilter conn_add_filter = nullptr;
    FnReadWriteDispatch read_write_dispatch = nullptr;
    FnConnUnref conn_unref = nullptr;
};

template <typename F>
bool loadSym(void* h, const char* name, F& out) {
    void* p = ::dlsym(h, name);
    if (!p) return false;
    std::memcpy(&out, &p, sizeof out);
    return true;
}

bool loadApi(void* h, DbusApi& a) {
    bool ok = true;
    ok &= loadSym(h, "dbus_error_init", a.error_init);
    ok &= loadSym(h, "dbus_error_is_set", a.error_is_set);
    ok &= loadSym(h, "dbus_error_free", a.error_free);
    ok &= loadSym(h, "dbus_bus_get", a.bus_get);
    ok &= loadSym(h, "dbus_connection_set_exit_on_disconnect", a.set_exit_on_disconnect);
    ok &= loadSym(h, "dbus_message_new_method_call", a.new_method_call);
    ok &= loadSym(h, "dbus_message_unref", a.msg_unref);
    ok &= loadSym(h, "dbus_message_iter_init_append", a.iter_init_append);
    ok &= loadSym(h, "dbus_message_iter_append_basic", a.iter_append_basic);
    ok &= loadSym(h, "dbus_connection_send_with_reply_and_block", a.send_reply_block);
    ok &= loadSym(h, "dbus_message_iter_init", a.msg_iter_init);
    ok &= loadSym(h, "dbus_message_iter_get_arg_type", a.iter_arg_type);
    ok &= loadSym(h, "dbus_message_iter_get_basic", a.iter_get_basic);
    ok &= loadSym(h, "dbus_message_iter_next", a.iter_next);
    ok &= loadSym(h, "dbus_message_iter_recurse", a.iter_recurse);
    ok &= loadSym(h, "dbus_message_get_type", a.msg_type);
    ok &= loadSym(h, "dbus_message_get_member", a.msg_member);
    ok &= loadSym(h, "dbus_bus_add_match", a.bus_add_match);
    ok &= loadSym(h, "dbus_connection_add_filter", a.conn_add_filter);
    ok &= loadSym(h, "dbus_connection_read_write_dispatch", a.read_write_dispatch);
    ok &= loadSym(h, "dbus_connection_unref", a.conn_unref);
    return ok;
}

// Lille XML-hjælper: værdien af attr="..." i et enkelt tag.
std::string attrOf(const std::string& tag, const char* attr) {
    const std::string key = std::string(attr) + "=\"";
    const size_t p = tag.find(key);
    if (p == std::string::npos) return "";
    const size_t b = p + key.size();
    const size_t e = tag.find('"', b);
    if (e == std::string::npos) return "";
    return tag.substr(b, e - b);
}

struct DArg {
    int type;
    const char* s = nullptr;
    long long i = 0;
    double d = 0;
};

DBusMessage* callArgs(const DbusApi& a, DBusConnection* conn, const char* dest, const char* path,
                      const char* iface, const char* method, const std::vector<DArg>& args) {
    DBusMessage* m = a.new_method_call(dest, path, iface, method);
    if (!m) return nullptr;
    DBusMessageIter it;
    if (!a.iter_init_append(m, &it)) { a.msg_unref(m); return nullptr; }
    for (const DArg& ar : args) {
        bool ok = false;
        if (ar.type == kTypeString) {
            ok = a.iter_append_basic(&it, ar.type, &ar.s);
        } else if (ar.type == kTypeInt32 || ar.type == kTypeBoolean) {
            int v = static_cast<int>(ar.i);
            ok = a.iter_append_basic(&it, ar.type, &v);
        } else if (ar.type == kTypeInt64 || ar.type == kTypeUInt64) {
            ok = a.iter_append_basic(&it, ar.type, &ar.i);
        } else if (ar.type == kTypeDouble) {
            ok = a.iter_append_basic(&it, ar.type, &ar.d);
        }
        if (!ok) { a.msg_unref(m); return nullptr; }
    }
    DBusError err;
    a.error_init(&err);
    DBusMessage* r = a.send_reply_block(conn, m, 5000, &err);
    if (a.error_is_set(&err)) {
        clog("WARN", std::string("D-Bus fejl ved ") + method + ": " + (err.message ? err.message : "?"));
        a.error_free(&err);
        a.msg_unref(m);
        return nullptr;
    }
    a.msg_unref(m);
    return r;
}

DBusMessage* call(const DbusApi& a, DBusConnection* conn, const char* dest, const char* path,
                  const char* iface, const char* method, const char* strArg) {
    DBusMessage* m = a.new_method_call(dest, path, iface, method);
    if (!m) return nullptr;
    if (strArg) {
        DBusMessageIter it;
        if (!a.iter_init_append(m, &it)) { a.msg_unref(m); return nullptr; }
        const char* s = strArg;
        if (!a.iter_append_basic(&it, kTypeString, &s)) { a.msg_unref(m); return nullptr; }
    }
    DBusError err;
    a.error_init(&err);
    DBusMessage* r = a.send_reply_block(conn, m, 5000, &err);
    if (a.error_is_set(&err)) {
        clog("WARN", std::string("D-Bus fejl ved ") + method + ": " + (err.message ? err.message : "?"));
        a.error_free(&err);
        a.msg_unref(m);
        return nullptr;
    }
    a.msg_unref(m);
    return r;
}

bool replyString(const DbusApi& a, DBusMessage* r, std::string& out) {
    if (!r) return false;
    DBusMessageIter it;
    if (!a.msg_iter_init(r, &it)) return false;
    if (a.iter_arg_type(&it) != kTypeString) return false;
    char* s = nullptr;
    a.iter_get_basic(&it, &s);
    if (s) out = s;
    return s != nullptr;
}

bool replyBool(const DbusApi& a, DBusMessage* r, bool& out) {
    if (!r) return false;
    DBusMessageIter it;
    if (!a.msg_iter_init(r, &it)) return false;
    if (a.iter_arg_type(&it) != kTypeBoolean) return false;
    int v = 0;
    a.iter_get_basic(&it, &v);
    out = v != 0;
    return true;
}

bool replyInt(const DbusApi& a, DBusMessage* r, int& out) {
    if (!r) return false;
    DBusMessageIter it;
    if (!a.msg_iter_init(r, &it)) return false;
    const int t = a.iter_arg_type(&it);
    if (t == kTypeInt32) {
        a.iter_get_basic(&it, &out);
        return true;
    }
    if (t == kTypeInt64) {
        long long v = 0;
        a.iter_get_basic(&it, &v);
        out = static_cast<int>(v);
        return true;
    }
    return false;
}

void replyStringArray(const DbusApi& a, DBusMessage* r, std::vector<std::string>& out) {
    if (!r) return;
    DBusMessageIter it;
    if (!a.msg_iter_init(r, &it)) return;
    if (a.iter_arg_type(&it) != kTypeArray) return;
    DBusMessageIter arr;
    a.iter_recurse(&it, &arr);
    while (a.iter_arg_type(&arr) != 0) {
        if (a.iter_arg_type(&arr) == kTypeString) {
            char* s = nullptr;
            a.iter_get_basic(&arr, &s);
            if (s) out.push_back(s);
        }
        if (!a.iter_next(&arr)) break;
    }
}

std::string join(const std::vector<std::string>& v, const char* sep) {
    std::string r;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) r += sep;
        r += v[i];
    }
    return r;
}

// Rekursiv udtrækning af typede værdier (håndterer av/a(d)/struct m.m.).
struct TVal {
    int type;
    double v;
};
int extractTyped(const DbusApi& a, DBusMessageIter* it, std::vector<TVal>& out, int depth) {
    if (depth > 5) return 0;
    int n = 0;
    for (;;) {
        const int t = a.iter_arg_type(it);
        if (t == 0) break;
        if (t == kTypeDouble) {
            double v = 0;
            a.iter_get_basic(it, &v);
            out.push_back({t, v});
            ++n;
        } else if (t == kTypeInt32 || t == kTypeUInt32 || t == kTypeBoolean) {
            int v = 0;
            a.iter_get_basic(it, &v);
            out.push_back({t, static_cast<double>(v)});
            ++n;
        } else if (t == kTypeInt64 || t == kTypeUInt64) {
            long long v = 0;
            a.iter_get_basic(it, &v);
            out.push_back({t, static_cast<double>(v)});
            ++n;
        } else if (t == kTypeArray || t == kTypeVariant || t == kTypeStruct) {
            DBusMessageIter sub;
            a.iter_recurse(it, &sub);
            n += extractTyped(a, &sub, out, depth + 1);
        }
        if (!a.iter_next(it)) break;
    }
    return n;
}

// Sammenfatning af Introspect-XML: [interface] method:..., signal:..., prop:...
std::string summarizeXml(const std::string& xml) {
    std::string out;
    size_t pos = 0;
    const auto addTag = [&](const std::string& tag, const char* kind) {
        std::string name = attrOf(tag, "name");
        if (name.empty()) return;
        if (!out.empty()) out += ", ";
        out += kind;
        out += ":";
        out += name;
    };
    while (pos < xml.size()) {
        const size_t itag = xml.find("<interface ", pos);
        const size_t stag = xml.find("<signal ", pos);
        const size_t mtag = xml.find("<method ", pos);
        const size_t ptag = xml.find("<property ", pos);
        size_t next = xml.size();
        char kind = 0;
        if (itag != std::string::npos) { next = itag; kind = 'i'; }
        if (stag != std::string::npos && stag < next) { next = stag; kind = 's'; }
        if (mtag != std::string::npos && mtag < next) { next = mtag; kind = 'm'; }
        if (ptag != std::string::npos && ptag < next) { next = ptag; kind = 'p'; }
        if (kind == 0) break;
        const size_t tagEnd = xml.find('>', next);
        if (tagEnd == std::string::npos) break;
        const std::string tag = xml.substr(next, tagEnd - next + 1);
        if (kind == 'i') {
            if (!out.empty()) out += " | ";
            out += "[" + attrOf(tag, "name") + "] ";
        } else if (kind == 's') {
            addTag(tag, "signal");
        } else if (kind == 'm') {
            addTag(tag, "method");
        } else if (kind == 'p') {
            addTag(tag, "prop");
        }
        pos = tagEnd + 1;
    }
    if (out.size() > 2000) out = out.substr(0, 2000) + "...";
    return out;
}

struct SignalInfo {
    std::string iface;
    std::string member;
    std::vector<std::pair<std::string, char>> args;
};

// Vælg data-signal (navn indeholder "data", ellers første signal) + start-iface.
SignalInfo pickSignal(const std::string& xml, std::string& startIface) {
    SignalInfo info;
    info.iface = "local.Sensor";
    info.member = "DataReceived";
    startIface = "local.Sensor";
    std::string bestIface, bestMember;
    bool haveAny = false;
    size_t pos = 0;
    std::string curIface;
    while (pos < xml.size()) {
        const size_t itag = xml.find("<interface ", pos);
        const size_t stag = xml.find("<signal ", pos);
        const size_t mtag = xml.find("<method ", pos);
        size_t next = xml.size();
        char kind = 0;
        if (itag != std::string::npos) { next = itag; kind = 'i'; }
        if (stag != std::string::npos && stag < next) { next = stag; kind = 's'; }
        if (mtag != std::string::npos && mtag < next) { next = mtag; kind = 'm'; }
        if (kind == 0) break;
        const size_t tagEnd = xml.find('>', next);
        if (tagEnd == std::string::npos) break;
        const std::string tag = xml.substr(next, tagEnd - next + 1);
        if (kind == 'i') {
            curIface = attrOf(tag, "name");
        } else if (kind == 's') {
            const std::string member = attrOf(tag, "name");
            if (!member.empty() && (!haveAny || containsNoCase(member, "data"))) {
                haveAny = true;
                bestIface = curIface;
                bestMember = member;
            }
        } else if (kind == 'm') {
            if (attrOf(tag, "name") == "start" && startIface == "local.Sensor")
                startIface = curIface.empty() ? "local.Sensor" : curIface;
        }
        pos = tagEnd + 1;
    }
    if (haveAny) {
        info.iface = bestIface.empty() ? "local.Sensor" : bestIface;
        info.member = bestMember;
        const size_t sigPos = xml.find("<signal name=\"" + info.member + "\"");
        if (sigPos != std::string::npos) {
            const size_t end = xml.find("</signal>", sigPos);
            const std::string block =
                xml.substr(sigPos, end == std::string::npos ? std::string::npos : end - sigPos);
            size_t p = 0;
            while ((p = block.find("<arg ", p)) != std::string::npos) {
                const size_t e = block.find('>', p);
                if (e == std::string::npos) break;
                const std::string atag = block.substr(p, e - p + 1);
                const std::string at = attrOf(atag, "type");
                if (!at.empty())
                    info.args.push_back({attrOf(atag, "name"), at.size() == 1 ? at[0] : '?'});
                p = e + 1;
            }
        }
    }
    return info;
}

// Vælg x/y/z ud af typede værdier: ved arg-navn fra introspection, ellers de
// sidste tre numeriske værdier (magneticField = (ts, niveau, rå, kalibreret)).
// Timestamp/metadata (|v| > 1e6) droppes altid.
bool pickXyz(const std::vector<TVal>& vals,
             const std::vector<std::pair<std::string, char>>& sigArgs, double& x, double& y,
             double& z) {
    if (vals.size() < 3) return false;
    std::vector<int> pool;
    for (size_t i = 0; i < vals.size(); ++i) {
        const int t = vals[i].type;
        if (t != kTypeDouble && t != kTypeInt32 && t != kTypeUInt32 && t != kTypeInt64 &&
            t != kTypeUInt64 && t != kTypeBoolean)
            continue;
        if (vals[i].v > 1.0e6 || vals[i].v < -1.0e6) continue;
        pool.push_back(static_cast<int>(i));
    }
    const auto rankOf = [&](const char* name) -> int {
        int rank = 0;
        for (const auto& sa : sigArgs) {
            if (sa.second != kTypeDouble) continue;
            if (iequals(sa.first.c_str(), name)) return rank;
            ++rank;
        }
        return -1;
    };
    const int rx = rankOf("x"), ry = rankOf("y"), rz = rankOf("z");
    if (rx >= 0 && ry >= 0 && rz >= 0 && static_cast<size_t>(rz) < pool.size()) {
        x = vals[static_cast<size_t>(pool[rx])].v;
        y = vals[static_cast<size_t>(pool[ry])].v;
        z = vals[static_cast<size_t>(pool[rz])].v;
        return true;
    }
    if (pool.size() >= 3) {
        const size_t b = pool.size() >= 6 ? pool.size() - 3 : 0;
        x = vals[static_cast<size_t>(pool[b])].v;
        y = vals[static_cast<size_t>(pool[b + 1])].v;
        z = vals[static_cast<size_t>(pool[b + 2])].v;
        return true;
    }
    return false;
}

struct Spec {
    const char* tag = "";
    const char* match = "";       // f.eks. "accel" eller "magnetometer"
    const char* fallbackId = "";  // f.eks. "accelerometersensor"
    std::vector<std::string> props;
    bool scanMode = false;
};

volatile sig_atomic_t g_stop = 0;
void onStopSignal(int) { g_stop = 1; }

void writeLine(int fd, const char* s) {
    ssize_t off = 0;
    const ssize_t n = static_cast<ssize_t>(std::strlen(s));
    while (off < n) {
        const ssize_t w = ::write(fd, s + off, static_cast<size_t>(n - off));
        if (w <= 0) return;
        off += w;
    }
}

void writeSample(int fd, double t, double x, double y, double z) {
    char buf[160];
    const int n = std::snprintf(buf, sizeof buf, "%.6f %.6f %.6f %.6f\n", t, x, y, z);
    if (n > 0) writeLine(fd, buf);
}

void reportLine(int fd, const std::string& s) { writeLine(fd, (s + "\n").c_str()); }

// Find sensor-service på systembussen; returnerer service-navnet (tom = ingen).
std::string findService(const DbusApi& a, DBusConnection* conn, std::vector<std::string>* allNames) {
    std::string service = "com.nokia.SensorService";
    bool owned = false;
    if (DBusMessage* r = call(a, conn, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                              "org.freedesktop.DBus", "NameHasOwner", service.c_str())) {
        replyBool(a, r, owned);
        a.msg_unref(r);
    }
    if (owned) return service;
    std::vector<std::string> names;
    if (DBusMessage* r = call(a, conn, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                              "org.freedesktop.DBus", "ListNames", nullptr)) {
        replyStringArray(a, r, names);
        a.msg_unref(r);
    }
    if (allNames) *allNames = names;
    std::string best;
    for (const std::string& n : names) {
        if (!containsNoCase(n, "sensor")) continue;
        if (best.empty() || (containsNoCase(n, "nokia") && !containsNoCase(best, "nokia")))
            best = n;
    }
    return best;
}

// Liste over child-noder fra et Introspect-XML på manager-objektet.
std::vector<std::string> nodeNames(const std::string& xml) {
    std::vector<std::string> out;
    size_t p = 0;
    while ((p = xml.find("<node name=\"", p)) != std::string::npos) {
        const size_t b = p + 12;
        const size_t e = xml.find('"', b);
        if (e == std::string::npos) break;
        out.push_back(xml.substr(b, e - b));
        p = e + 1;
    }
    return out;
}

// --- scan-tilstand: fuld rapport på fd --------------------------------------
int scanChild(int fd, const DbusApi& a, DBusConnection* conn) {
    std::vector<std::string> names;
    const std::string service = findService(a, conn, &names);
    {
        std::vector<std::string> hits;
        for (const std::string& n : names)
            if (containsNoCase(n, "sensor")) hits.push_back(n);
        reportLine(fd, "ListNames=" + std::to_string(names.size()) + " sensor-navne=" +
                           (hits.empty() ? std::string("(ingen)") : join(hits, ",")));
    }
    if (service.empty()) {
        reportLine(fd, "service=INGEN sensor-tjeneste på systembussen");
        return 5;
    }
    reportLine(fd, "service=" + service);

    std::string manager = "/SensorManager";
    std::string managerXml;
    for (const char* m : {"/SensorManager", "/"}) {
        std::string x;
        if (DBusMessage* r = call(a, conn, service.c_str(), m,
                                  "org.freedesktop.DBus.Introspectable", "Introspect", nullptr)) {
            replyString(a, r, x);
            a.msg_unref(r);
        }
        if (!x.empty()) {
            manager = m;
            managerXml = x;
            break;
        }
    }
    const std::vector<std::string> nodes = nodeNames(managerXml);
    reportLine(fd, "manager=" + manager + " nodes=" +
                       (nodes.empty() ? std::string("(ingen)") : join(nodes, ",")));
    reportLine(fd, "manager-API=" + summarizeXml(managerXml));

    // Introspect hver interessant node (magnetometer/kompas/orientation/accel).
    for (const std::string& node : nodes) {
        const bool interesting =
            containsNoCase(node, "magnetometer") || containsNoCase(node, "compass") ||
            containsNoCase(node, "magnetic") || containsNoCase(node, "orientation") ||
            containsNoCase(node, "accel");
        if (!interesting) continue;
        const std::string path = manager + (manager == "/" ? "" : "/") + node;
        std::string xml;
        if (DBusMessage* r = call(a, conn, service.c_str(), path.c_str(),
                                  "org.freedesktop.DBus.Introspectable", "Introspect", nullptr)) {
            replyString(a, r, xml);
            a.msg_unref(r);
        }
        reportLine(fd, "node=" + path);
        reportLine(fd, "  API=" + (xml.empty() ? std::string("(introspect fejlede)") : summarizeXml(xml)));
        if (containsNoCase(node, "magnetometer") || containsNoCase(node, "compass") ||
            containsNoCase(node, "magnetic")) {
            // GetAll på sensor-interfacet: alle properties med værdier.
            std::string startIface;
            const SignalInfo sig = pickSignal(xml, startIface);
            const std::vector<std::string> ifaces = {sig.iface, "local.Sensor", "local.Sensor.Proximity"};
            for (const std::string& iface : ifaces) {
                if (DBusMessage* r = call(a, conn, service.c_str(), path.c_str(),
                                          "org.freedesktop.DBus.Properties", "GetAll",
                                          iface.c_str())) {
                    DBusMessageIter it;
                    if (a.msg_iter_init(r, &it) && a.iter_arg_type(&it) == kTypeArray) {
                        DBusMessageIter arr;
                        a.iter_recurse(&it, &arr);
                        while (a.iter_arg_type(&arr) != 0) {
                            if (a.iter_arg_type(&arr) == kTypeStruct) {
                                DBusMessageIter st;
                                a.iter_recurse(&arr, &st);
                                std::string key;
                                if (a.iter_arg_type(&st) == kTypeString) {
                                    char* s = nullptr;
                                    a.iter_get_basic(&st, &s);
                                    if (s) key = s;
                                }
                                if (!key.empty() && a.iter_next(&st)) {
                                    std::vector<TVal> tv;
                                    extractTyped(a, &st, tv, 0);
                                    std::string line = "  prop " + key + " =";
                                    for (const TVal& v : tv) {
                                        char b[48];
                                        std::snprintf(b, sizeof b, " %.6g", v.v);
                                        line += b;
                                    }
                                    reportLine(fd, line);
                                }
                            }
                            if (!a.iter_next(&arr)) break;
                        }
                    }
                    a.msg_unref(r);
                }
            }
        }
    }
    return 0;
}

// --- live-tilstand ------------------------------------------------------------
struct ChildCtx {
    DbusApi api;
    int fd = -1;
    std::string member;
    std::vector<std::pair<std::string, char>> sigArgs;
    long long received = 0;
    double lastEmitT = -1e9;
    std::vector<std::string> props;
};

void emitSample(ChildCtx& c, double x, double y, double z) {
    c.lastEmitT = nowSec();
    writeSample(c.fd, nowSec(), x, y, z);
    ++c.received;
}

int filterCb(DBusConnection*, DBusMessage* msg, void* user) {
    ChildCtx* c = static_cast<ChildCtx*>(user);
    if (c->api.msg_type(msg) != kMsgSignal) return 0;
    const char* member = c->api.msg_member(msg);
    if (!member || !iequals(member, c->member.c_str())) return 0;
    DBusMessageIter it;
    if (!c->api.msg_iter_init(msg, &it)) return 0;
    std::vector<TVal> vals;
    extractTyped(c->api, &it, vals, 0);
    double x = 0, y = 0, z = 0;
    if (!pickXyz(vals, c->sigArgs, x, y, z)) return 0;
    emitSample(*c, x, y, z);
    return 0;
}

int liveChild(int fd, const Spec& spec, const DbusApi& a, DBusConnection* conn) {
    std::string service = findService(a, conn, nullptr);
    if (service.empty()) {
        clog("WARN", "ingen sensor-service fundet på systembussen");
        return 5;
    }
    clog("INFO", "service=" + service);

    std::string manager = "/SensorManager";
    std::string managerXml;
    for (const char* m : {"/SensorManager", "/"}) {
        std::string x;
        if (DBusMessage* r = call(a, conn, service.c_str(), m,
                                  "org.freedesktop.DBus.Introspectable", "Introspect", nullptr)) {
            replyString(a, r, x);
            a.msg_unref(r);
        }
        if (!x.empty()) {
            manager = m;
            managerXml = x;
            break;
        }
    }
    std::string sensorId = spec.fallbackId;
    for (const std::string& node : nodeNames(managerXml)) {
        if (containsNoCase(node, spec.match)) {
            sensorId = node;
            break;
        }
    }
    const std::string sensorPath = manager + (manager == "/" ? "" : "/") + sensorId;
    clog("INFO", "manager=" + manager + " sensorId=" + sensorId + " path=" + sensorPath);

    // loadPlugin/requestSensor — fejl her er ikke fatale (auto-load).
    const std::string kManagerIface = "local.SensorManager";
    for (const std::string& p : {sensorId, sensorId + "adaptor", sensorId + "sensor"}) {
        bool ok = false;
        if (DBusMessage* r = call(a, conn, service.c_str(), manager.c_str(), kManagerIface.c_str(),
                                  "loadPlugin", p.c_str())) {
            replyBool(a, r, ok);
            a.msg_unref(r);
        }
        clog("INFO", "loadPlugin(" + p + ") -> " + (ok ? "true" : "false/fejl"));
        if (ok) break;
    }
    int session = -1;
    {
        DBusMessage* r = callArgs(a, conn, service.c_str(), manager.c_str(), kManagerIface.c_str(),
                                  "requestSensor",
                                  {{kTypeString, sensorId.c_str()},
                                   {kTypeInt64, nullptr, static_cast<long long>(::getpid()), 0}});
        if (r) {
            replyInt(a, r, session);
            a.msg_unref(r);
        }
        clog("INFO", "requestSensor(" + sensorId + ", pid) -> session=" + std::to_string(session));
    }

    std::string xml;
    if (DBusMessage* r = call(a, conn, service.c_str(), sensorPath.c_str(),
                              "org.freedesktop.DBus.Introspectable", "Introspect", nullptr)) {
        replyString(a, r, xml);
        a.msg_unref(r);
    }
    clog("INFO", "sensor-API: " + summarizeXml(xml));
    std::string startIface;
    const SignalInfo sig = pickSignal(xml, startIface);

    {
        const long long pid = static_cast<long long>(::getpid());
        const std::vector<std::vector<DArg>> cands = {
            {{kTypeInt32, nullptr, session, 0}},
            {{kTypeInt64, nullptr, session, 0}},
            {{kTypeInt64, nullptr, pid, 0}, {kTypeInt32, nullptr, session, 0}},
            {{kTypeInt32, nullptr, session, 0}, {kTypeInt64, nullptr, pid, 0}},
        };
        const char* sigNames[] = {"i", "x", "xi", "ix"};
        for (size_t k = 0; k < cands.size(); ++k) {
            if (DBusMessage* r = callArgs(a, conn, service.c_str(), sensorPath.c_str(),
                                          startIface.c_str(), "start", cands[k])) {
                a.msg_unref(r);
                clog("INFO", std::string("start(") + sigNames[k] + ") OK");
                break;
            }
        }
    }

    const std::string rule = std::string("type='signal',path='") + sensorPath +
                             "',interface='" + sig.iface + "',member='" + sig.member + "'";
    DBusError err;
    a.error_init(&err);
    a.bus_add_match(conn, rule.c_str(), &err);
    if (a.error_is_set(&err)) {
        a.error_free(&err);
        a.error_init(&err);
        a.bus_add_match(conn, (std::string("type='signal',path='") + sensorPath + "'").c_str(), &err);
        if (a.error_is_set(&err)) a.error_free(&err);
    } else {
        a.error_free(&err);
    }

    ChildCtx ctx;
    ctx.api = a;
    ctx.fd = fd;
    ctx.member = sig.member;
    ctx.sigArgs = sig.args;
    ctx.props = spec.props;
    a.conn_add_filter(conn, reinterpret_cast<void*>(&filterCb), &ctx, nullptr);
    // Autodetektion: data-agtige properties fra sensorens egen XML tilføjes.
    {
        size_t p = 0;
        while ((p = xml.find("property name=\"", p)) != std::string::npos) {
            const size_t b = p + 15;
            const size_t e = xml.find('"', b);
            if (e == std::string::npos) break;
            const std::string prop = xml.substr(b, e - b);
            if (containsNoCase(prop, "field") || containsNoCase(prop, "xyz") ||
                containsNoCase(prop, "raw")) {
                bool known = false;
                for (const std::string& k : ctx.props)
                    if (iequals(k.c_str(), prop.c_str())) { known = true; break; }
                if (!known) ctx.props.push_back(prop);
            }
            p = e + 1;
        }
    }

    char hdr[320];
    std::snprintf(hdr, sizeof hdr, "# sensord tag=%s service=%s path=%s signal=%s.%s\n", spec.tag,
                  service.c_str(), sensorPath.c_str(), sig.iface.c_str(), sig.member.c_str());
    writeLine(fd, hdr);
    clog("INFO", std::string("lytter på ") + sig.iface + "." + sig.member + " på " + sensorPath);

    const double t0 = nowSec();
    double lastHb = t0;
    double lastPoll = 0.0;
    while (!g_stop) {
        a.read_write_dispatch(conn, 20);
        const double t = nowSec();
        // Poll data-properties ved 50 Hz så længe ingen prøve er EMITTERET for
        // nylig — signaler der ikke kan parses kan så ikke fryse strømmen.
        if (t - ctx.lastEmitT > 0.1 && t - lastPoll >= 0.020) {
            lastPoll = t;
            for (const std::string& prop : ctx.props) {
                if (DBusMessage* r = callArgs(a, conn, service.c_str(), sensorPath.c_str(),
                                              "org.freedesktop.DBus.Properties", "Get",
                                              {{kTypeString, sig.iface.c_str()},
                                               {kTypeString, prop.c_str()}})) {
                    DBusMessageIter it;
                    if (a.msg_iter_init(r, &it)) {
                        std::vector<TVal> tv;
                        extractTyped(a, &it, tv, 0);
                        double x = 0, y = 0, z = 0;
                        if (pickXyz(tv, sig.args, x, y, z)) {
                            emitSample(ctx, x, y, z);
                            a.msg_unref(r);
                            break;
                        }
                    }
                    a.msg_unref(r);
                }
            }
        }
        if (t - lastHb >= 2.0) {
            lastHb = t;
            char m[160];
            std::snprintf(m, sizeof m, "dispatch kører — modtaget %lld prøver (%.0fs)", ctx.received,
                          t - t0);
            clog("INFO", m);
        }
    }
    return 0;
}

int childMain(int fd, const Spec& spec) {
    ::signal(SIGPIPE, SIG_IGN);
    ::signal(SIGTERM, onStopSignal);
    ::signal(SIGINT, onStopSignal);
    g_childTag = spec.tag;

    void* h = nullptr;
    for (const char* c : {"libdbus-1.so.3", "/usr/lib64/libdbus-1.so.3", "/usr/lib/libdbus-1.so.3",
                         "libdbus-1.so"}) {
        h = ::dlopen(c, RTLD_NOW | RTLD_LOCAL);
        if (h) break;
    }
    if (!h) {
        clog("WARN", std::string("libdbus ikke fundet: ") + ::dlerror());
        return 3;
    }
    DbusApi a;
    if (!loadApi(h, a)) {
        clog("WARN", "libdbus manglede symboler — sensord ikke brugbar her");
        return 3;
    }
    DBusError err;
    a.error_init(&err);
    DBusConnection* conn = a.bus_get(kBusSystem, &err);
    if (!conn || a.error_is_set(&err)) {
        clog("WARN", std::string("systembus ikke tilgængelig: ") + (err.message ? err.message : "?"));
        a.error_free(&err);
        return 4;
    }
    a.set_exit_on_disconnect(conn, 0);
    const int rc = spec.scanMode ? scanChild(fd, a, conn) : liveChild(fd, spec, a, conn);
    a.conn_unref(conn);
    return rc;
}

// Læs én linje fra fd med poll-timeout; buffer overskydende bytes i buf.
bool readLineBuffered(int fd, int timeoutMs, std::string& buf, std::string& out) {
    for (;;) {
        const size_t nl = buf.find('\n');
        if (nl != std::string::npos) {
            out = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            return true;
        }
        struct pollfd pfd { fd, POLLIN, 0 };
        const int r = ::poll(&pfd, 1, timeoutMs);
        if (r <= 0) return false;
        char tmp[4096];
        const ssize_t n = ::read(fd, tmp, sizeof tmp);
        if (n <= 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
    }
}

// Fælles parent-del: pipe + fork af child, zombie-fri lukning, linje-læsning.
class SensordSourceBase {
public:
    virtual ~SensordSourceBase() { closeBase(); }

    std::string detail() const { return detail_; }

    bool openBase(const Spec& spec) {
        int fds[2];
        if (::pipe(fds) != 0) return false;
        const pid_t pid = ::fork();
        if (pid < 0) {
            ::close(fds[0]);
            ::close(fds[1]);
            return false;
        }
        if (pid == 0) {
            ::close(fds[0]);
            const int rc = childMain(fds[1], spec);
            ::close(fds[1]);
            ::_exit(rc);
        }
        ::close(fds[1]);
        fd_ = fds[0];
        pid_ = pid;
        std::string header;
        if (readLineBuffered(fd_, 8000, buf_, header)) {
            if (!header.empty() && header[0] == '#')
                detail_ = header.substr(1);
            else
                buf_ = header + "\n" + buf_;
        } else {
            clog("WARN", "sensord-child svarede ikke (ingen systembus/sensord?)");
            closeBase();
            return false;
        }
        if (detail_.empty()) detail_ = "sensord via system-D-Bus";
        return true;
    }

    bool readRaw(double& t, double& x, double& y, double& z, int timeoutMs) {
        if (fd_ < 0) return false;
        for (;;) {
            std::string line;
            if (!readLineBuffered(fd_, timeoutMs, buf_, line)) {
                if (pid_ > 0 && !reaped_ && detail::reapChildNoBlock(pid_, 100)) reaped_ = true;
                return false;
            }
            if (line.empty() || line[0] == '#') continue;
            if (std::sscanf(line.c_str(), "%lf %lf %lf %lf", &t, &x, &y, &z) == 4) return true;
        }
    }

    void closeBase() {
        if (pid_ > 0 && !reaped_) {
            ::kill(pid_, SIGTERM);
            if (!detail::reapChildNoBlock(pid_, 1000)) detail::reapChildKill(pid_, 2000);
            reaped_ = true;
        }
        pid_ = -1;
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

protected:
    int fd_ = -1;
    pid_t pid_ = -1;
    bool reaped_ = false;
    std::string detail_;
    std::string buf_;
};

class SensordSource : public SensordSourceBase, public IVecSource {
public:
    explicit SensordSource(std::string kind) : kind_(std::move(kind)) {}
    std::string name() const override { return "sensord"; }
    std::string detail() const override { return SensordSourceBase::detail(); }
    bool open() override {
        if (kind_ == "accel")
            return openBase(Spec{"accel", "accel", "accelerometersensor", {"xyz", "rawxyz"}, false});
        return openBase(Spec{"mag", "magnetometer", "magnetometersensor",
                             {"magneticField", "rawxyz", "xyz", "rawXyz", "calibratedXyz"}, false});
    }
    bool read(Sample& out, int timeoutMs) override {
        double t, x, y, z;
        if (!readRaw(t, x, y, z, timeoutMs)) return false;
        out = {t, {x, y, z}};
        return true;
    }
    void close() override { closeBase(); }

private:
    std::string kind_;
};

}  // namespace

std::unique_ptr<IVecSource> makeSensordSource(const std::string& kind) {
    return std::unique_ptr<IVecSource>(new SensordSource(kind));
}

std::string sensordScanReport(int timeoutMs) {
    std::string report;
    const bool ok = detail::runGuarded(
        [](int fd) {
            const int rc = childMain(fd, Spec{"scan", "", "", {}, true});
            (void)rc;
        },
        timeoutMs, report);
    if (!ok) {
        log("WARN", "sensord-scan: child nåede ikke at svare inden " +
                        std::to_string(timeoutMs) + " ms — dræbt og høstet");
        return "";
    }
    return report;
}

}  // namespace nordr
