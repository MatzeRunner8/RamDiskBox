// rdbctl gegen einen nachgebildeten Dienst.
#define FAKEWIN_ACTIVE
#include "fakewin.h"
#define wmain ctl_wmain
#include "ctl/main.cpp"
#undef wmain

static int Ctl(std::initializer_list<const wchar_t*> args, std::wstring* out = nullptr)
{
    std::vector<wchar_t*> v{ (wchar_t*)L"rdbctl.exe" };
    for (auto a : args) v.push_back((wchar_t*)a);
    v.push_back(nullptr);
    int rc = ctl_wmain((int)v.size() - 1, v.data());
    std::wstring o = fw::Output();
    if (out) *out = o;
    return rc;
}

TEST("R04", "rdbctl update ... letter= auf einen vergebenen Buchstaben: abgelehnt, bevor ein aelterer Dienst ihn ueberschreibt")
{
    std::vector<std::wstring> sent;
    fw::pipe = [&](const Message& q, Message& r, std::wstring*) {
        r = Message::Ok();
        if (q.cmd == L"LIST") {
            for (auto l : { L"R", L"S" }) {
                VolumeConfig c;
                c.letter = *l;
                c.size = 64ull << 20;
                c.image = std::wstring(L"C:\\Images\\") + l + L".img";
                r.sections.push_back({ l, c.ToKV() });
            }
            return true;
        }
        sent.push_back(q.cmd + L" " + q.Get(L"letter") + L" " + q.Get(L"from"));
        return true;
    };
    std::wstring o;
    CHECK(Ctl({ L"update", L"R", L"letter=S" }, &o) == 1);
    CHECKM(sent.empty() && o.find(L"S: gibt es bereits ein RAM-Laufwerk") != std::wstring::npos, t::U8(o));
    CHECK(Ctl({ L"update", L"R", L"letter=Q" }, &o) == 0);
    CHECKM(sent.size() == 1 && sent[0] == L"UPDATE Q R", t::U8(o));
}
