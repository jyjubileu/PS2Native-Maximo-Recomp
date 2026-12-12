// JSON mínimo para o IPC com o backend (REX-NATIVE-03): objetos, listas, textos (UTF-8, com \uXXXX), números, booleanos e
// null. Sem dependências. Só o necessário para ler as respostas de launcher.py --ipc e montar os pedidos.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace json {

struct Valor {
    enum class Tipo { nulo, booleano, numero, texto, lista, objeto } tipo = Tipo::nulo;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Valor> l;
    std::map<std::string, Valor> o;

    const Valor& operator[](const std::string& k) const {
        static const Valor vazio;
        auto it = o.find(k);
        return it == o.end() ? vazio : it->second;
    }
    const Valor& operator[](size_t i) const {
        static const Valor vazio;
        return i < l.size() ? l[i] : vazio;
    }
    bool nulo() const { return tipo == Tipo::nulo; }
    bool verdade() const { return tipo == Tipo::booleano ? b : tipo == Tipo::numero ? n != 0 : tipo == Tipo::texto ? !s.empty() : !nulo(); }
    std::string str(const std::string& padrao = "") const {
        if (tipo == Tipo::texto) return s;
        if (tipo == Tipo::numero) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.15g", n);
            return buf;
        }
        if (tipo == Tipo::booleano) return b ? "true" : "false";
        return padrao;
    }
    double num(double padrao = 0) const { return tipo == Tipo::numero ? n : padrao; }
};

namespace detalhe {
inline void espacos(const char*& p) { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p; }
inline void utf8(std::string& s, uint32_t c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) s += char(0xC0 | c >> 6), s += char(0x80 | (c & 63));
    else if (c < 0x10000) s += char(0xE0 | c >> 12), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
    else s += char(0xF0 | c >> 18), s += char(0x80 | (c >> 12 & 63)), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
}
inline bool texto(const char*& p, std::string& s) {
    if (*p != '"') return false;
    ++p;
    while (*p && *p != '"') {
        if (*p != '\\') { s += *p++; continue; }
        ++p;
        switch (*p) {
        case 'n': s += '\n'; break;
        case 't': s += '\t'; break;
        case 'r': s += '\r'; break;
        case 'b': s += '\b'; break;
        case 'f': s += '\f'; break;
        case 'u': {
            uint32_t c = std::strtoul(std::string(p + 1, 4).c_str(), nullptr, 16);
            p += 4;
            if (c >= 0xD800 && c < 0xDC00 && p[1] == '\\' && p[2] == 'u') {  // par substituto
                const uint32_t baixo = std::strtoul(std::string(p + 3, 4).c_str(), nullptr, 16);
                c = 0x10000 + ((c - 0xD800) << 10) + (baixo - 0xDC00);
                p += 6;
            }
            utf8(s, c);
            break;
        }
        default: s += *p;  // \" \\ \/
        }
        if (*p) ++p;
    }
    if (*p != '"') return false;
    ++p;
    return true;
}
inline bool valor(const char*& p, Valor& v, int profundidade = 0) {
    if (profundidade > 64) return false;
    espacos(p);
    if (*p == '{') {
        v.tipo = Valor::Tipo::objeto;
        ++p;
        espacos(p);
        if (*p == '}') return ++p, true;
        for (;;) {
            espacos(p);
            std::string k;
            if (!texto(p, k)) return false;
            espacos(p);
            if (*p++ != ':') return false;
            if (!valor(p, v.o[k], profundidade + 1)) return false;
            espacos(p);
            if (*p == ',') { ++p; continue; }
            if (*p == '}') return ++p, true;
            return false;
        }
    }
    if (*p == '[') {
        v.tipo = Valor::Tipo::lista;
        ++p;
        espacos(p);
        if (*p == ']') return ++p, true;
        for (;;) {
            v.l.emplace_back();
            if (!valor(p, v.l.back(), profundidade + 1)) return false;
            espacos(p);
            if (*p == ',') { ++p; continue; }
            if (*p == ']') return ++p, true;
            return false;
        }
    }
    if (*p == '"') return v.tipo = Valor::Tipo::texto, texto(p, v.s);
    if (!std::strncmp(p, "true", 4)) return v.tipo = Valor::Tipo::booleano, v.b = true, p += 4, true;
    if (!std::strncmp(p, "false", 5)) return v.tipo = Valor::Tipo::booleano, v.b = false, p += 5, true;
    if (!std::strncmp(p, "null", 4)) return p += 4, true;
    char* fim = nullptr;
    v.n = std::strtod(p, &fim);
    if (fim == p) return false;
    v.tipo = Valor::Tipo::numero;
    p = fim;
    return true;
}
}  // namespace detalhe

inline bool ler(const std::string& texto, Valor& v) {
    const char* p = texto.c_str();
    return detalhe::valor(p, v);
}

// Texto JSON entre aspas (para montar pedidos).
inline std::string aspas(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') r += '\\', r += char(c);
        else if (c == '\n') r += "\\n";
        else if (c == '\r') r += "\\r";
        else if (c == '\t') r += "\\t";
        else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            r += buf;
        } else r += char(c);
    }
    return r + "\"";
}


// Valor -> texto JSON (canal de teste do host).
inline std::string escrever(const Valor& v) {
    switch (v.tipo) {
    case Valor::Tipo::nulo: return "null";
    case Valor::Tipo::booleano: return v.b ? "true" : "false";
    case Valor::Tipo::numero: {
        char b[40];
        std::snprintf(b, sizeof b, "%.17g", v.n);
        return b;
    }
    case Valor::Tipo::texto: return aspas(v.s);
    case Valor::Tipo::lista: {
        std::string r = "[";
        for (size_t i = 0; i < v.l.size(); ++i) r += (i ? "," : "") + escrever(v.l[i]);
        return r + "]";
    }
    case Valor::Tipo::objeto: {
        std::string r = "{";
        bool primeiro = true;
        for (const auto& [k, x] : v.o) r += (primeiro ? "" : ",") + aspas(k) + ":" + escrever(x), primeiro = false;
        return r + "}";
    }
    }
    return "null";
}

}  // namespace json
