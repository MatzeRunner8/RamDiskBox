// Ersatz fuer defender.cpp: Die Tests beruehren den echten Defender nie.
#include "svc/host.h"
namespace rdb {
bool DefenderExclusion(bool, const std::wstring&, std::wstring& err, bool* permanent)
{
    err = L"(Test: Defender nicht vorhanden)";
    if (permanent) *permanent = true;
    return false;
}
bool DefenderHasExclusion(const std::wstring&, bool& has, bool& hidden, std::wstring& err, bool* permanent)
{
    has = hidden = false;
    err = L"(Test: Defender nicht vorhanden)";
    if (permanent) *permanent = true;
    return false;
}
}
