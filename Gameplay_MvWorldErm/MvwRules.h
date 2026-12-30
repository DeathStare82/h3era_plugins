// Renewal rules: when a list of 7 artifacts is filled again. No game code here, only day arithmetic.
#pragma once

namespace mvw
{
constexpr int MONTH_DAYS = 28;
constexpr int MAX_RENEW_DAYS = 10000;

struct RenewRule
{
    int days = -1; // -1 = as the game does it (or as the general rule says), 0 = never, N = every N days
    int day = 1;   // which day of those N days: 1..N

    bool Own() const { return days >= 0; }
};

inline RenewRule MonthlyRule()
{
    RenewRule rule;
    rule.days = MONTH_DAYS;
    return rule;
}

inline RenewRule NeverRule()
{
    RenewRule rule;
    rule.days = 0;
    return rule;
}

// ERM passes 0 for a value left out, so day 0 means day 1. A day after the end of the period is its last day.
inline RenewRule MakeRule(int days, int day)
{
    RenewRule rule;
    rule.days = days < 0 ? -1 : (days > MAX_RENEW_DAYS ? MAX_RENEW_DAYS : days);
    rule.day = day < 1 || rule.days < 1 ? 1 : (day > rule.days ? rule.days : day);
    return rule;
}

// today: 1 = the first day of the game. The stock of day 1 is the one the map starts with, so nothing is due then.
inline bool IsDue(const RenewRule &rule, int today)
{
    return rule.days > 0 && today > 1 && (today - 1) % rule.days == rule.day - 1;
}

// The next day after today on which the rule is due, 0 = never.
inline int NextDue(const RenewRule &rule, int today)
{
    if (rule.days <= 0)
        return 0;
    const int phase = (today - 1) % rule.days;
    int wait = rule.day - 1 - phase;
    if (wait <= 0)
        wait += rule.days;
    return today + wait;
}
} // namespace mvw
