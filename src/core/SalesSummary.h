#pragma once
// Сводка продаж по владельцам и профит от цены базы. Без winrt: работает с любым типом
// с полями owner, currency, amount, base — это позволяет тестировать сводку в tests/Tests.cpp.
#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace sales {

struct SummaryRow {
    std::string owner;
    int sales=0;
    double profit=0;
    int noBase=0;
    int priced=0;   // divine-продажи с известной базой: по ним и посчитан профит
};

// История трейда pathofexile2.com отдаёт валюту строкой «divine»; «Div» — то же самое в другом
// написании. Пустая строка divine не считается: складывать неизвестную валюту в divine-профит нельзя.
inline bool isDivine(std::string_view currency) {
    std::string lower;
    lower.reserve(currency.size());
    for (char c:currency) lower+=char(std::tolower(static_cast<unsigned char>(c)));
    return lower=="divine" || lower=="div";
}

// Профит продажи: цена минус база. Без положительной базы профит неизвестен — продажа
// остаётся в списке, но в сумму не входит.
template<class Sale>
double profitOf(const Sale& sale) {
    return sale.base>0 ? sale.amount-sale.base : 0;
}

template<class Sale>
double baseAt(const Sale& sale,const std::map<std::string,double>& prices) {
    if (sale.base>0) return sale.base;
    if (prices.empty() || sale.time.empty()) return 0;
    auto it=prices.upper_bound(sale.time);
    return it==prices.begin()?0:std::prev(it)->second;
}

// Порядок строк: владельцы по алфавиту, «без аккаунта» (пустой owner) последним.
template<class Sale>
std::vector<SummaryRow> summarize(const std::vector<Sale>& sales,const std::map<std::string,double>& prices={}) {
    std::map<std::string,SummaryRow> byOwner;
    for (const auto& sale:sales) {
        auto& row=byOwner[sale.owner];
        row.owner=sale.owner;
        ++row.sales;
        if (!isDivine(sale.currency)) continue;   // прочая валюта не измеряется в divine и «без базы» не считается
        const auto base=baseAt(sale,prices);
        if (base>0) { row.profit+=sale.amount-base; ++row.priced; }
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