#pragma once
// Именованные значения, которые меняются от патчей игры и сервисов: трейд-статы, имена
// предметов, маркеры модов, хосты, интервалы ретраев и лимиты. Дефолты в kv побайтово равны
// литералам, которые раньше лежали в файлах назначения; рантайм-зеркало appConfig заполняется
// из секции [Consts] roller.ini (loadConsts в src/MagebloodRoller.cpp) до запуска фоновых задач,
// дальше только чтение. Чистый заголовок: только std, никаких Win32/winrt.
#ifndef POEFIXER_PLUGIN_VERSION
#define POEFIXER_PLUGIN_VERSION "0.8.5"
#endif
#ifndef POEFIXER_PLUGIN_VERSION_W
#define POEFIXER_PLUGIN_VERSION_W L"0.8.5"   // держать в синхроне с POEFIXER_PLUGIN_VERSION
#endif

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kv {

// ——— Диапазон эффекта пояса (compile-time: самолётесты Roll/PriceRules/SalesRules) ———
inline constexpr int kEffectMin=25;
inline constexpr int kEffectMax=50;
inline constexpr int kDupEffectOffset=3;   // цена «дублевого» пояса = эффект минус этот сдвиг

// ——— User-Agent всех HTTP-клиентов ———
inline constexpr std::string_view kUserAgent="POE2FixerPlugin/" POEFIXER_PLUGIN_VERSION " (+https://github.com/NikZip/MagebloodRoller)";
inline constexpr std::wstring_view kUserAgentW=L"POE2FixerPlugin/" POEFIXER_PLUGIN_VERSION_W L" (+https://github.com/NikZip/MagebloodRoller)";
inline constexpr std::wstring_view kUserAgentShortW=L"POE2FixerPlugin/" POEFIXER_PLUGIN_VERSION_W;

// ——— Трейдовое API (поиск лотов) ———
inline constexpr std::wstring_view kTradeHost=L"www.pathofexile.com";
inline constexpr std::wstring_view kTradeApiPrefix=L"/api/trade2/";
inline constexpr std::string_view kStatIdCharmSlots="implicit.stat_1416292992";
inline constexpr std::string_view kStatIdEffect="explicit.stat_3874491706";
inline constexpr std::string_view kStatIdLegacyPrefix="explicit.stat_264262054|";
inline constexpr std::string_view kTradeRealm="poe2";
inline constexpr std::string_view kSkipLeagues[]={"Standard","Hardcore","HC "};
inline constexpr std::string_view kBaselineBody=R"({"query":{"status":{"option":"securable"},"name":"Mageblood","type":"Utility Belt","stats":[{"type":"and","filters":[]}],"filters":{"trade_filters":{"filters":{"price":{"option":"divine"},"collapse":{"option":"true"},"indexed":{"option":"1day"}},"disabled":false},"type_filters":{"filters":{"category":{"option":"accessory.belt"},"rarity":{"option":"unique"}}},"misc_filters":{"filters":{"mutated":{"option":"false"},"corrupted":{"option":"false"},"mirrored":{"option":"false"},"sanctified":{"option":"false"},"twice_corrupted":{"option":"false"}},"disabled":false}}},"sort":{"price":"asc"}})";
inline constexpr int kFetchLotLimit=10;
inline constexpr int kTradeTimeouts[4]={3000,3500,3500,5000};   // resolve/connect/send/receive
inline constexpr uint64_t kMaxTradeReply=4194304;
inline constexpr uint64_t kRetryTradeStartMs=30000;

// ——— Прокси-ветка через curl.exe ———
inline constexpr int kCurlConnectTimeout=5;
inline constexpr int kCurlMaxTime=12;
inline constexpr int kCurlWaitMs=2000;
inline constexpr unsigned kStatus429NoRetryMs=1800000;
inline constexpr unsigned kStatus429Ms=60000;
inline constexpr unsigned kStatusOtherMs=30000;
inline constexpr std::pair<unsigned,unsigned> kReserveShort={2,3};   // резерв для коротких окон
inline constexpr std::pair<unsigned,unsigned> kReserveLong={3,4};    // резерв для окон >= 6 ч

// ——— История продаж pathofexile2.com ———
inline constexpr std::wstring_view kHistoryHost=L"pathofexile2.com";
inline constexpr std::wstring_view kHistoryApiPrefix=L"/api/trade/history/poe2/";
inline constexpr int kHistoryTimeouts[4]={5000,8000,10000,15000};
inline constexpr uint64_t kMaxHistoryReply=16777216;

// ——— Firebase (продажи группы, цены, ники) ———
inline constexpr std::wstring_view kFirebaseHost=L"magebloodselled-default-rtdb.europe-west1.firebasedatabase.app";
inline constexpr std::wstring_view kFirebaseSalesPath=L"/groups/friends/sales";
inline constexpr std::wstring_view kFirebasePricesPath=L"/groups/friends/prices";
inline constexpr std::wstring_view kFirebaseUsersPath=L"/groups/friends/users";
inline constexpr std::wstring_view kFirebaseAuthHost=L"securetoken.googleapis.com";
inline constexpr std::wstring_view kFirebaseIdentityHost=L"identitytoolkit.googleapis.com";
inline constexpr int kFirebaseTimeouts[4]={3000,4000,6000,8000};
inline constexpr uint64_t kMaxFirebaseReply=8388608;
inline constexpr unsigned kTokenMarginSec=300;   // запас перерегистрации токена
inline constexpr unsigned kTokenMinSec=60;
inline constexpr double kTokenFallbackSec=3600;

// ——— Интервалы ретраев и обновления цен, мс ———
inline constexpr uint64_t kRetrySuccessMs=1200000;
inline constexpr uint64_t kRetryErrorMs=300000;
inline constexpr uint64_t kRetryUnauthorizedMs=1800000;
inline constexpr uint64_t kRetryStartFailedMs=60000;
inline constexpr uint64_t kBaseRefreshMs=600000;    // обновление базовой цены
inline constexpr uint64_t kBaseFallbackMs=60000;    // повтор при пустой выдаче базы
inline constexpr uint64_t kQuoteTtlMs=600000;       // жизнь котировки в кэше
inline constexpr uint64_t kOfflinePauseMs=30000;    // пауза маршрута при offline
inline constexpr uint64_t kDefaultDelayMs=4000;     // задержка между запросами по умолчанию

// ——— Опрос и тайминги реролла, мс ———
inline constexpr uint64_t kPollPricesMs=150;
inline constexpr uint64_t kPollIdleMs=750;
inline constexpr uint64_t kPhaseDeadlineMs=10000;
inline constexpr uint64_t kActionDeadlineMs=3500;
inline constexpr uint64_t kCountdownMs=5000;
inline constexpr uint64_t kStartGraceMs=4000;
inline constexpr uint64_t kNoticeMs=6000;
inline constexpr std::array<std::array<int,3>,3> kSpeedTimings{{{80,100,33},{40,50,24},{25,35,16}}};   // hover/select/poll

// ——— Бюджет рейт-лимитов трейда: окно в секундах → максимум запросов ———
inline constexpr std::pair<unsigned,unsigned> kBudgetWindows[]={{10,3},{60,10},{300,20},{21600,450}};

// ——— Лимиты размеров и sanity-границы ———
inline constexpr uint64_t kMaxCredFile=65536;
inline constexpr uint64_t kMaxCacheFile=16777216;
inline constexpr double kMaxPrice=1000000;
inline constexpr double kMaxAmount=1e15;
inline constexpr unsigned kCookieMinLen=16;
inline constexpr unsigned kCookieMaxLen=4096;

// ——— Детекция армещённого Omen по скриншоту рамки ———
inline constexpr int kOmenMinSize=8;
inline constexpr int kOmenMaxSize=512;
inline constexpr int kOmenRescanRed=16;    // меньше — перепроверка через Sleep
inline constexpr int kOmenRescanSleepMs=250;
inline constexpr int kOmenArmedRed=4;     // столько красных пикселей — armed

// ——— Имена предметов и локализации ———
inline constexpr std::string_view kDivineNames[]={"Divine Orb","Божественная сфера"};
inline constexpr std::string_view kDivineItemPath="Metadata/Items/Currency/CurrencyModValues";
inline constexpr std::string_view kMagebloodNames[]={"Mageblood","Волшебная кровь"};
inline constexpr std::string_view kOmenNames[]={"Omen of the Blessed"};

// ——— Ключи модов в инвентаре (inspect) ———
inline constexpr std::string_view kEffectStatKey="local_unique_mages_legacy_effect_+%_per_duplicate_mages_legacy";
inline constexpr std::string_view kLegacyStatKeyPrefix="local_unique_mages_legacy_";

// ——— Маркеры модов в истории трейда ———
inline constexpr std::string_view kModMarkerEffect="All Mage's Legacies have ";
inline constexpr std::string_view kModMarkerCharmSlot=" Charm Slot";
inline constexpr std::string_view kModHasPrefix="Has ";
inline constexpr std::string_view kModLegacyPrefix="legacy of ";
inline constexpr std::string_view kThePrefix="the ";

// ——— UI ———
inline constexpr int kSalesPageSize=25;
inline constexpr int kHistoryPageSize=20;
inline constexpr std::string_view kDefaultHistoryLeague="League";

}  // namespace kv

// Рантайм-зеркало настраиваемых значений: заполняется дефолтами kv, затем loadConsts
// перекрывает их из roller.ini [Consts]. Пустой/некорректный ключ оставляет дефолт.
struct Consts {
    // Трейдовое API
    std::wstring tradeHost{kv::kTradeHost};
    std::wstring tradeApiPrefix{kv::kTradeApiPrefix};
    std::string statIdCharmSlots{kv::kStatIdCharmSlots};
    std::string statIdEffect{kv::kStatIdEffect};
    std::string statIdLegacyPrefix{kv::kStatIdLegacyPrefix};
    std::string tradeRealm{kv::kTradeRealm};
    std::vector<std::string> skipLeagues{std::begin(kv::kSkipLeagues),std::end(kv::kSkipLeagues)};
    std::string baselineBody;   // пусто = встроенный kv::kBaselineBody
    int fetchLotLimit=kv::kFetchLotLimit;
    std::array<int,4> tradeTimeouts{kv::kTradeTimeouts[0],kv::kTradeTimeouts[1],kv::kTradeTimeouts[2],kv::kTradeTimeouts[3]};
    uint64_t maxTradeReply=kv::kMaxTradeReply;
    uint64_t retryTradeStartMs=kv::kRetryTradeStartMs;
    // Прокси-ветка
    int curlConnectTimeout=kv::kCurlConnectTimeout;
    int curlMaxTime=kv::kCurlMaxTime;
    int curlWaitMs=kv::kCurlWaitMs;
    unsigned status429NoRetryMs=kv::kStatus429NoRetryMs;
    unsigned status429Ms=kv::kStatus429Ms;
    unsigned statusOtherMs=kv::kStatusOtherMs;
    std::pair<unsigned,unsigned> reserveShort=kv::kReserveShort;
    std::pair<unsigned,unsigned> reserveLong=kv::kReserveLong;
    // История
    std::wstring historyHost{kv::kHistoryHost};
    std::wstring historyApiPrefix{kv::kHistoryApiPrefix};
    std::array<int,4> historyTimeouts{kv::kHistoryTimeouts[0],kv::kHistoryTimeouts[1],kv::kHistoryTimeouts[2],kv::kHistoryTimeouts[3]};
    uint64_t maxHistoryReply=kv::kMaxHistoryReply;
    // Firebase
    std::wstring firebaseHost{kv::kFirebaseHost};
    std::wstring firebaseSalesPath{kv::kFirebaseSalesPath};
    std::wstring firebasePricesPath{kv::kFirebasePricesPath};
    std::wstring firebaseUsersPath{kv::kFirebaseUsersPath};
    std::wstring firebaseAuthHost{kv::kFirebaseAuthHost};
    std::wstring firebaseIdentityHost{kv::kFirebaseIdentityHost};
    std::array<int,4> firebaseTimeouts{kv::kFirebaseTimeouts[0],kv::kFirebaseTimeouts[1],kv::kFirebaseTimeouts[2],kv::kFirebaseTimeouts[3]};
    uint64_t maxFirebaseReply=kv::kMaxFirebaseReply;
    unsigned tokenMarginSec=kv::kTokenMarginSec;
    unsigned tokenMinSec=kv::kTokenMinSec;
    double tokenFallbackSec=kv::kTokenFallbackSec;
    // Интервалы, мс
    uint64_t retrySuccessMs=kv::kRetrySuccessMs;
    uint64_t retryErrorMs=kv::kRetryErrorMs;
    uint64_t retryUnauthorizedMs=kv::kRetryUnauthorizedMs;
    uint64_t retryStartFailedMs=kv::kRetryStartFailedMs;
    uint64_t baseRefreshMs=kv::kBaseRefreshMs;
    uint64_t baseFallbackMs=kv::kBaseFallbackMs;
    uint64_t quoteTtlMs=kv::kQuoteTtlMs;
    uint64_t offlinePauseMs=kv::kOfflinePauseMs;
    uint64_t defaultDelayMs=kv::kDefaultDelayMs;
    uint64_t pollPricesMs=kv::kPollPricesMs;
    uint64_t pollIdleMs=kv::kPollIdleMs;
    uint64_t phaseDeadlineMs=kv::kPhaseDeadlineMs;
    uint64_t actionDeadlineMs=kv::kActionDeadlineMs;
    uint64_t countdownMs=kv::kCountdownMs;
    uint64_t startGraceMs=kv::kStartGraceMs;
    uint64_t noticeMs=kv::kNoticeMs;
    std::array<std::array<int,3>,3> speedTimings=kv::kSpeedTimings;
    // Бюджет рейт-лимитов
    std::array<std::pair<unsigned,unsigned>,4> budgetWindows{kv::kBudgetWindows[0],kv::kBudgetWindows[1],kv::kBudgetWindows[2],kv::kBudgetWindows[3]};
    // Лимиты и sanity-границы
    uint64_t maxCredFile=kv::kMaxCredFile;
    uint64_t maxCacheFile=kv::kMaxCacheFile;
    double maxPrice=kv::kMaxPrice;
    double maxAmount=kv::kMaxAmount;
    uint64_t cookieMinLen=kv::kCookieMinLen;
    uint64_t cookieMaxLen=kv::kCookieMaxLen;
    // Omen
    int omenMinSize=kv::kOmenMinSize;
    int omenMaxSize=kv::kOmenMaxSize;
    int omenRescanRed=kv::kOmenRescanRed;
    int omenRescanSleepMs=kv::kOmenRescanSleepMs;
    int omenArmedRed=kv::kOmenArmedRed;
    // Имена предметов и маркеры модов
    std::vector<std::string> divineNames{std::begin(kv::kDivineNames),std::end(kv::kDivineNames)};
    std::string divineItemPath{kv::kDivineItemPath};
    std::vector<std::string> magebloodNames{std::begin(kv::kMagebloodNames),std::end(kv::kMagebloodNames)};
    std::vector<std::string> omenNames{std::begin(kv::kOmenNames),std::end(kv::kOmenNames)};
    std::string effectStatKey{kv::kEffectStatKey};
    std::string legacyStatKeyPrefix{kv::kLegacyStatKeyPrefix};
    std::string modMarkerEffect{kv::kModMarkerEffect};
    std::string modMarkerCharmSlot{kv::kModMarkerCharmSlot};
    std::string modHasPrefix{kv::kModHasPrefix};
    std::string modLegacyPrefix{kv::kModLegacyPrefix};
    std::string thePrefix{kv::kThePrefix};
    // UI
    int salesPageSize=kv::kSalesPageSize;
    int historyPageSize=kv::kHistoryPageSize;
    std::string defaultHistoryLeague{kv::kDefaultHistoryLeague};
};

inline Consts appConfig;
