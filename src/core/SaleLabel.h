#pragma once
#include "net/TradeHistory.h"
#include <cstdio>

namespace sales {
inline std::string formatAmount(double value) {
    char buffer[64];
    std::snprintf(buffer,sizeof(buffer),"%.6f",value);
    std::string text=buffer;
    while (!text.empty() && text.back()=='0') text.pop_back();
    if (!text.empty() && text.back()=='.') text.pop_back();
    return text.empty()?"0":text;
}
inline std::string signedAmount(double value) { return value>=0 ? std::string("+")+formatAmount(value) : formatAmount(value); }

struct SaleLabel {
    std::string text;
    int r=255,g=255,b=255;
    bool operator==(const SaleLabel&) const=default;
};
inline bool showOverlay(bool showPrices,const std::vector<history::Sale>& sales) {
    return showPrices || !sales.empty();
}
inline std::optional<SaleLabel> saleLabel(const std::vector<history::Sale>& sales,
        const std::map<std::string,double>& prices,const roller::Legacy& values,int effect,roller::Result decision) {
    if (decision!=roller::Keep || sales.empty()) return std::nullopt;
    const auto* sold=history::bestFor(sales,values,effect);
    if (!sold || !isDivine(sold->currency)) return std::nullopt;
    const double base=baseAt(*sold,prices);
    if (!(base>0)) return SaleLabel{"—"};
    const double profit=sold->amount-base;
    auto text=signedAmount(profit);
    if (sold->effect>=0) text+="/"+std::to_string(sold->effect)+"%";
    if (profit>0) return SaleLabel{text,110,255,140};
    if (profit<0) return SaleLabel{text,255,110,110};
    return SaleLabel{text};
}
}
