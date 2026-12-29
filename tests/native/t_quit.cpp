// R03: portable Instanz beenden (Oberflaeche, Setup, Diensteinrichtung). Die Instanz laeuft als eigener Prozess.
#include "harness.h"
using namespace rdb;
using namespace t;

#ifndef RDB_BASELINE
TEST("R03", "Instanz beenden: Rueckfrage je Laufwerk, ein Ja gilt nur fuer das genannte")
{
    const std::wstring p = Work() + L"\\P.img", q = Work() + L"\\T.img";
    HostProc inst({ L"O=" + Work() + L"\\O.img", L"P=" + p, L"T=" + q, L"Q=" });
    REQUIRE(inst.Running());
    for (auto& f : { p, q }) CreateDirectoryW(f.c_str(), nullptr);   // lassen sich nicht speichern
    std::wstring err;
    CHECK(!QuitHost(nullptr, err));
    CHECKM(err.find(L"P:") != std::wstring::npos, U8(err));
    CHECK(inst.Running() && HostProc::List(L'O')[L"state"] == L"dismounted" && ExistsFile(Work() + L"\\O.img"));
    for (wchar_t l : { L'P', L'T', L'Q' }) CHECKM(HostProc::List(l)[L"state"] == L"mounted" && HostProc::List(l)[L"files"] == L"1", U8(Letter(l)));

    std::vector<std::wstring> asked;
    CHECK(!QuitHost([&](const std::wstring& why) { asked.push_back(why); return asked.size() == 1; }, err));   // P ja, T nein
    CHECKM(asked.size() == 2 && asked[0].find(L"P:") != std::wstring::npos && asked[1].find(L"T:") != std::wstring::npos, std::to_string(asked.size()));
    CHECK(inst.Running() && HostProc::List(L'P')[L"state"] == L"dismounted");
    for (wchar_t l : { L'T', L'Q' }) CHECKM(HostProc::List(l)[L"state"] == L"mounted" && HostProc::List(l)[L"files"] == L"1", U8(Letter(l)));

    asked.clear();
    CHECK(QuitHost([&](const std::wstring& why) { asked.push_back(why); return true; }, err) && err.empty());
    CHECKM(asked.size() == 1, std::to_string(asked.size()));
    CHECK(!inst.Running() && HostProc::Finished());
    CHECK(QuitHost(nullptr, err) && err.empty());   // laeuft nicht mehr
    for (auto& f : { p, q }) RemoveDirectoryW(f.c_str());
}

TEST("R03", "Instanz bis 1.7.4 beenden: vorher einzeln speichern, danach auf das Ende des Prozesses warten")
{
    std::wstring err;
    {
        HostProc inst({ L"O=C:\\o.img", L"P=", L"Q-C:\\q.img" }, L"alt");
        REQUIRE(inst.Running());
        WriteBytes(Work() + L"\\gesperrt", { 1 });   // Speichern scheitert: nichts beenden
        CHECK(!QuitHost(nullptr, err) && err == L"O: Image nicht gespeichert");
        int asked = 0;
        CHECK(!QuitHost([&](const std::wstring&) { asked++; return false; }, err) && asked == 1);
        std::string got;
        for (auto& c : HostProc::Commands()) got += c + "|";
        CHECKM(got == "LIST |SAVE O|LIST |SAVE O|", got);
        DeleteFileW((Work() + L"\\gesperrt").c_str());
        CHECK(QuitHost(nullptr, err) && err.empty());
        CHECK(HostProc::Finished());                 // es wird erst nach der Antwort gespeichert
        CHECK(HostProc::Commands().back() == "QUIT ");
    }
    HostProc inst({ L"O=C:\\o.img" }, L"alt");
    REQUIRE(inst.Running());
    WriteBytes(Work() + L"\\gesperrt", { 1 });
    CHECK(QuitHost([](const std::wstring&) { return true; }, err));
    CHECK(HostProc::Finished());
}
#endif
