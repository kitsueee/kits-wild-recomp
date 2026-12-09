// Stand-in for Cemu's Account.h (botw-recomp, MIT): a single local account.
#pragma once
#include "Common/precompiled.h"
class Account {
public:
    static const Account& GetAccount(uint32) { static Account a; return a; }
    std::wstring_view GetMiiName() const { return L"Player"; }
};
