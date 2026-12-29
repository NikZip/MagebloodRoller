#pragma once
// Сводка продаж по владельцам и профит от цены базы. Без winrt: работает с любым типом
// с полями owner, currency, amount, base — это позволяет тестировать сводку в Tests.cpp.
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace sales {

struct SummaryRow {
    std::string owner;
    int sales=0;
    double profit=0;
    int noBase=0;
};

// Профит продажи: цена минус база. Без положительной базы профит неизвестен — продажа
// остаётся в списке, но в сумму не входит и считается «без базы».
template<class Sale>
double profitOf(const Sale& sale) {
    return sale.base>0 ? sale.amount-sale.base : 0;
}

// Порядок строк: владельцы по алфавиту, «без аккаунта» (пустой owner) последним.
template<class Sale>
std::vector<SummaryRow> summarize(const std::vector<Sale>& sales) {
    std::map<std::string,SummaryRow> byOwner;
    for (const auto& sale:sales) {
        auto& row=byOwner[sale.owner];
        row.owner=sale.owner;
        ++row.sales;
        if (sale.base>0) { if (sale.currency=="Div") row.profit+=profitOf(sale); }
        else ++row.noBase;
    }
    std::vector<SummaryRow> rows;
    rows.reserve(byOwner.size());
    for (auto& entry:byOwner) rows.push_back(entry.second);
    std::stable_sort(rows.begin(),rows.end(),[](const SummaryRow& a,const SummaryRow& b){
        if (a.owner.empty()!=b.owner.empty()) return !a.owner.empty();
        return a.owner<b.owner;
    });
    return rows;
}

// Дополнить уже известную продажу пустым владельцем и нулевой базой из свежей копии.
template<class Sale>
void fillKnown(Sale& known,const Sale& fresh) {
    if (known.owner.empty()) known.owner=fresh.owner;
    if (known.base<=0) known.base=fresh.base;
}

}  // namespace sales