#include "PoolingContract.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <vector>

// Port of NSPLIB pooling_contract_selection/pooling.py. Constraint names follow the Pyomo model (con_e*, con_c*).
// All functions in F[1..] are of the form g <= 0, an equality is pushed as g and -g.

namespace {

constexpr int NI = 5;   // feeds
constexpr int NJ = 3;   // products
constexpr int NL = 4;   // pools
constexpr int NK = 2;   // qualities
constexpr int NS = 3;   // scenarios
constexpr int NU = PoolingContract::NU;   // contract binaries per feed
using Contract = PoolingContract::Contract;
constexpr Contract UF = PoolingContract::UF, UB = PoolingContract::UB, UD = PoolingContract::UD,
                   UB1 = PoolingContract::UB1, UB2 = PoolingContract::UB2, UD1 = PoolingContract::UD1,
                   UD2 = PoolingContract::UD2;

const double AL[NI] = {0, 0, 0, 0, 0};
const double AU[NI] = {300, 250, 0, 0, 300};
const double SL[NL] = {0, 0, 0, 0};
const double SU[NL] = {400, 0, 0, 500};
const double base_d[NJ] = {5.7, 6.2, 6.8};
const double base_DU[NJ] = {229, 173, 284};
const double alpha[NL] = {310, 470, 380, 510};
const double beta[NL] = {1.1, 0.9, 1.05, 0.8};
const double delta[NI] = {260, 70, 150, 190, 110};
const double xi[NI] = {0.5, 0.8, 0.6, 0.55, 0.7};
const double C[NI][NK] = {{0.13, 0.87}, {0.89, 0.11}, {0.69, 0.31}, {0.28, 0.72}, {0.35, 0.65}};
const double PU[NJ][NK] = {{0.56, 0.44}, {0.30, 0.70}, {0.41, 0.59}};
const double PL[NJ][NK] = {{0.56, 0.44}, {0.30, 0.70}, {0.41, 0.59}};
const double tau[NS] = {0.3, 0.4, 0.3};
const double ratio[NS] = {0.7, 1.0, 1.3};
const double psi_f = 0.5, psi_d1 = 0.55, psi_d2 = 0.4, psi_b1 = 0.55, psi_b2 = 0.48;   // same for every feed and scenario

double sigma_b(int i) { return AU[i - 1] / 2; }
double sigma_d(int i) { return AU[i - 1] / 3 * 2; }
double DU(int j, int s) { return base_DU[j - 1] * ratio[s]; }   // s 0-based
double d(int j, int /*s*/) { return base_d[j - 1]; }
double DUmax(int j) { return base_DU[j - 1] * *std::max_element(ratio, ratio + NS); }

// fields of the per feed block (continuous variables)
enum Feed { CT = 0, CTF, CTB, CTD, BF, BD, BD1, BD2, BD11, BD12, BB, BB1, BB2, NFEED };
const char* feedNames[NFEED] = {"CT", "CTf", "CTb", "CTd", "Bf", "Bd", "Bd1", "Bd2", "Bd11", "Bd12", "Bb", "Bb1", "Bb2"};

// Optimal contract binaries of the MINLP (Gurobi, 3 scenarios, feeds {1,2,5}, pools {1,4}, objective -1338.247128),
// [scenario][feed 1, 2, 5][uf, ub, ud, ub1, ub2, ud1, ud2]
const std::vector<std::vector<std::array<int, NU>>> defaultContracts = {
    {{0, 1, 0, 0, 1, 1, 0}, {0, 1, 0, 0, 1, 1, 0}, {0, 0, 1, 0, 0, 1, 0}},
    {{0, 1, 0, 0, 1, 1, 0}, {0, 1, 0, 0, 1, 1, 0}, {0, 1, 0, 0, 1, 1, 0}},
    {{0, 1, 0, 0, 1, 1, 0}, {0, 1, 0, 0, 1, 1, 0}, {0, 1, 0, 0, 1, 1, 0}}};

// second stage block: y[l,j] (nL*NJ), q[i,l] (nI*nL), feed blocks (nI*NFEED)
struct Layout {
    int nI, nL;
    int y(int lk, int j) const { return lk * NJ + (j - 1); }
    int q(int ik, int lk) const { return nL * NJ + ik * nL + lk; }
    int f(int ik, int field) const { return nL * NJ + nI * nL + ik * NFEED + field; }
    int size() const { return nL * NJ + nI * nL + nI * NFEED; }
};

void addEq(std::vector<mc::FFVar>& cons, const mc::FFVar& e) { cons.push_back(e); cons.push_back(-e); }
void addLE(std::vector<mc::FFVar>& cons, const mc::FFVar& e) { cons.push_back(e); }

/// Scenario s (0-based) for the block at column ss; first stage columns: S[pools...] then A[feeds...].
mc::FFVar scenarioBlock(std::vector<mc::FFVar>& v, const std::vector<int>& feeds, const std::vector<int>& pools,
                        const std::vector<std::array<int, NU>>& u, int ss, int s, double share,
                        std::vector<mc::FFVar>& cons) {
    const int nI = static_cast<int>(feeds.size()), nL = static_cast<int>(pools.size());
    const Layout lay{nI, nL};
    auto Sv = [&](int lk) -> mc::FFVar& { return v[lk]; };
    auto Av = [&](int ik) -> mc::FFVar& { return v[nL + ik]; };
    auto Y = [&](int lk, int j) -> mc::FFVar& { return v[ss + lay.y(lk, j)]; };
    auto Q = [&](int ik, int lk) -> mc::FFVar& { return v[ss + lay.q(ik, lk)]; };
    auto Fv = [&](int ik, int field) -> mc::FFVar& { return v[ss + lay.f(ik, field)]; };
    auto feedFlow = [&](int ik) {   // sum_{l,j} q[i,l] * y[l,j]
        mc::FFVar e = Q(ik, 0) * Y(0, 1);
        for (int lk = 0; lk < nL; ++lk)
            for (int j = 1; j <= NJ; ++j)
                if (lk > 0 || j > 1) e += Q(ik, lk) * Y(lk, j);
        return e;
    };
    auto productFlow = [&](int j) {   // sum_l y[l,j]
        mc::FFVar e = Y(0, j);
        for (int lk = 1; lk < nL; ++lk) e += Y(lk, j);
        return e;
    };
    auto productQuality = [&](int j, int k) {   // sum_{l,i} C[i,k] q[i,l] y[l,j]
        mc::FFVar e = C[feeds[0] - 1][k - 1] * Q(0, 0) * Y(0, j);
        for (int lk = 0; lk < nL; ++lk)
            for (int ik = 0; ik < nI; ++ik)
                if (lk > 0 || ik > 0) e += C[feeds[ik] - 1][k - 1] * Q(ik, lk) * Y(lk, j);
        return e;
    };

    for (int ik = 0; ik < nI; ++ik) addLE(cons, feedFlow(ik) - Av(ik));                    // con_e2
    for (int lk = 0; lk < nL; ++lk) {                                                       // con_e3
        mc::FFVar e = Y(lk, 1);
        for (int j = 2; j <= NJ; ++j) e += Y(lk, j);
        addLE(cons, e - Sv(lk));
    }
    for (int j = 1; j <= NJ; ++j) addLE(cons, productFlow(j) - DU(j, s));                   // con_e5
    for (int lk = 0; lk < nL; ++lk) {                                                       // con_e6 (theta = 1)
        mc::FFVar e = Q(0, lk);
        for (int ik = 1; ik < nI; ++ik) e += Q(ik, lk);
        addEq(cons, e - 1.0);
    }
    for (int j = 1; j <= NJ; ++j)
        for (int k = 1; k <= NK; ++k) {
            addLE(cons, PL[j - 1][k - 1] * productFlow(j) - productQuality(j, k));          // con_e8
            addLE(cons, productQuality(j, k) - PU[j - 1][k - 1] * productFlow(j));          // con_e9
        }
    for (int ik = 0; ik < nI; ++ik) {
        const int i = feeds[ik];
        auto F = [&](int field) -> mc::FFVar& { return Fv(ik, field); };
        const double uf = u[ik][UF], ub = u[ik][UB], ud = u[ik][UD], ub1 = u[ik][UB1], ub2 = u[ik][UB2],
                     ud1 = u[ik][UD1], ud2 = u[ik][UD2];
        addEq(cons, feedFlow(ik) - F(BF) - F(BD) - F(BB));                                  // con_c1
        // con_c2, con_c4, con_c6: AL[i] * u <= B, vacuous when AL[i] = 0
        if (AL[i - 1] != 0) {
            addLE(cons, AL[i - 1] * uf - F(BF));
            addLE(cons, AL[i - 1] * ud - F(BD));
            addLE(cons, AL[i - 1] * ub - F(BB));
        }
        addLE(cons, F(BF) - AU[i - 1] * uf);                                                // con_c3
        addLE(cons, F(BD) - AU[i - 1] * ud);                                                // con_c5
        addLE(cons, F(BB) - AU[i - 1] * ub);                                                // con_c7
        // con_c8 (uf + ub + ud <= lambda) and con_c22 (ub1 + ub2 == ub) hold for the fixed values, see the constructor
        addEq(cons, F(CT) - F(CTF) - F(CTB) - F(CTD));                                      // con_c9
        addEq(cons, F(CTF) - psi_f * F(BF));                                                // con_c10
        addEq(cons, F(CTD) - psi_d1 * F(BD1) - psi_d2 * F(BD2));                            // con_c11
        addEq(cons, F(BD) - F(BD1) - F(BD2));                                               // con_c12
        addEq(cons, F(BD1) - F(BD11) - F(BD12));                                            // con_c13
        addLE(cons, F(BD11) - sigma_d(i) * ud1);                                            // con_c14
        addEq(cons, F(BD12) - sigma_d(i) * ud2);                                            // con_c15
        addLE(cons, F(BD2) - AU[i - 1] * ud2);                                              // con_c16
        addEq(cons, F(CTB) - psi_b1 * F(BB1) - psi_b2 * F(BB2));                            // con_c17
        addEq(cons, F(BB) - F(BB1) - F(BB2));                                               // con_c18
        addLE(cons, F(BB1) - sigma_b(i) * ub1);                                             // con_c19
        addLE(cons, sigma_b(i) * ub2 - F(BB2));                                             // con_c20
        addLE(cons, F(BB2) - AU[i - 1] * ub2);                                              // con_c21
    }

    // objective: share * first stage cost + tau_s * (purchase cost - sales)
    double fixedCost = 0;
    for (int i : feeds) fixedCost += delta[i - 1];
    for (int l : pools) fixedCost += alpha[l - 1];
    mc::FFVar first = fixedCost + beta[pools[0] - 1] * Sv(0);
    for (int lk = 1; lk < nL; ++lk) first += beta[pools[lk] - 1] * Sv(lk);
    for (int ik = 0; ik < nI; ++ik) first += xi[feeds[ik] - 1] * Av(ik);
    mc::FFVar second = Fv(0, CT);
    for (int ik = 1; ik < nI; ++ik) second += Fv(ik, CT);
    for (int j = 1; j <= NJ; ++j) second += -d(j, s) * productFlow(j);
    return share * first + tau[s] * second;
}

std::vector<int> checkIds(std::vector<int> ids, int maxId, const char* what) {
    if (ids.empty()) throw std::invalid_argument(std::string("PoolingContract: select at least one ") + what);
    std::sort(ids.begin(), ids.end());
    for (size_t k = 0; k < ids.size(); ++k)
        if (ids[k] < 1 || ids[k] > maxId || (k > 0 && ids[k] == ids[k - 1]))
            throw std::invalid_argument(std::string("PoolingContract: ") + what + " ids must be distinct and in [1, " +
                                        std::to_string(maxId) + "]");
    return ids;
}

} // namespace

PoolingContract::PoolingContract(BranchingStrategy branching_strategy, std::vector<int> feeds, std::vector<int> pools,
                                 std::vector<std::vector<std::array<int, NU>>> contracts)
    : STModel() {
    this->branching_strategy = branching_strategy;
    this->selected_feeds = checkIds(feeds, NI, "feed");
    this->selected_pools = checkIds(pools, NL, "pool");
    if (contracts.empty()) {
        if (this->selected_feeds != std::vector<int>{1, 2, 5} || this->selected_pools != std::vector<int>{1, 4})
            throw std::invalid_argument("PoolingContract: give the contract binaries when feeds/pools differ from the default");
        contracts = defaultContracts;
    }
    if (contracts.size() != NS) throw std::invalid_argument("PoolingContract: contracts needs one entry per scenario");
    for (auto& sc : contracts) {
        if (sc.size() != this->selected_feeds.size())
            throw std::invalid_argument("PoolingContract: contracts needs one entry per selected feed");
        for (auto& u : sc) {
            for (int b : u) if (b != 0 && b != 1) throw std::invalid_argument("PoolingContract: contract values must be 0/1");
            if (u[UF] + u[UB] + u[UD] > 1) throw std::invalid_argument("PoolingContract: uf + ub + ud <= lambda = 1 violated");
            if (u[UB1] + u[UB2] != u[UB]) throw std::invalid_argument("PoolingContract: ub1 + ub2 == ub violated");
        }
    }
    this->contracts = contracts;
    for (int s = 0; s < NS; ++s) this->scenario_names.push_back(static_cast<ScenarioNames>(s));
    this->scenario_name = ScenarioNames::SCENARIO1;
    this->probability = 1.0 / NS;

    const int nI = static_cast<int>(selected_feeds.size()), nL = static_cast<int>(selected_pools.size());
    // first stage: S[l] for selected pools, then A[i] for selected feeds
    for (int lk = 0; lk < nL; ++lk) {
        const int l = selected_pools[lk];
        this->first_stage_IX.push_back(mc::Interval(SL[l - 1], SU[l - 1]));
        this->first_stage_map["S[" + std::to_string(l) + "]"] = lk;
    }
    for (int ik = 0; ik < nI; ++ik) {
        const int i = selected_feeds[ik];
        this->first_stage_IX.push_back(mc::Interval(AL[i - 1], AU[i - 1]));
        this->first_stage_map["A[" + std::to_string(i) + "]"] = nL + ik;
    }

    // second stage, one scenario block. The Pyomo variables have no upper bounds; these are implied by the constraints:
    // y[l,j] <= min(S[l], DU[j,s]), purchases <= flow of feed i <= A[i] <= AU[i], cost <= 0.55 * purchases.
    const Layout lay{nI, nL};
    std::vector<mc::Interval> ss(lay.size());
    auto set = [&](int idx, double lb, double ub, const std::string& name) {
        ss[idx] = mc::Interval(lb, ub);
        this->second_stage_map[name] = idx;
    };
    for (int lk = 0; lk < nL; ++lk)
        for (int j = 1; j <= NJ; ++j) {
            const int l = selected_pools[lk];
            set(lay.y(lk, j), 0, std::min(SU[l - 1], DUmax(j)), "y[" + std::to_string(l) + "," + std::to_string(j) + "]");
        }
    for (int ik = 0; ik < nI; ++ik)
        for (int lk = 0; lk < nL; ++lk)
            set(lay.q(ik, lk), 0, 1,
                "q[" + std::to_string(selected_feeds[ik]) + "," + std::to_string(selected_pools[lk]) + "]");
    for (int ik = 0; ik < nI; ++ik) {
        const int i = selected_feeds[ik];
        const double a = AU[i - 1];
        const double ub[NFEED] = {0.55 * a, psi_f * a, 0.55 * a, 0.55 * a,   // CT CTf CTb CTd
                                  a, a, a, a, sigma_d(i), sigma_d(i),         // Bf Bd Bd1 Bd2 Bd11 Bd12
                                  a, sigma_b(i), a};                          // Bb Bb1 Bb2
        for (int f = 0; f < NFEED; ++f)
            set(lay.f(ik, f), 0, ub[f], std::string(feedNames[f]) + "[" + std::to_string(i) + "]");
    }
    this->second_stage_IX = ss;
}

void PoolingContract::buildDAG() {
    const ScenarioNames sn = this->scenario_name;
    const int n1 = static_cast<int>(this->first_stage_IX.size());
    const int nvars = n1 + static_cast<int>(this->second_stage_IX.size());
    this->X[sn].resize(nvars);
    for (int i = 0; i < nvars; ++i) this->X[sn][i].set(&this->DAG[sn]);

    std::vector<mc::FFVar> constraints;
    mc::FFVar objective = scenarioBlock(this->X[sn], selected_feeds, selected_pools, contracts[static_cast<int>(sn)], n1,
                                        static_cast<int>(sn), this->probability, constraints);
    std::vector<mc::FFVar> functions{objective};
    functions.insert(functions.end(), constraints.begin(), constraints.end());
    this->F[sn] = functions;
}

void PoolingContract::buildFullModelDAG() {
    // second_stage_IX is the concatenation of all scenario blocks after convertToCentralizedModel()
    const int n1 = static_cast<int>(this->first_stage_IX.size());
    const int nss = Layout{static_cast<int>(selected_feeds.size()), static_cast<int>(selected_pools.size())}.size();
    if (static_cast<int>(this->second_stage_IX.size()) != nss * static_cast<int>(this->scenario_names.size()))
        throw std::runtime_error("PoolingContract::buildFullModelDAG: call convertToCentralizedModel() first");
    const ScenarioNames sn = ScenarioNames::SCENARIO1;
    const int nvars = n1 + static_cast<int>(this->second_stage_IX.size());
    this->X[sn].resize(nvars);
    for (int i = 0; i < nvars; ++i) this->X[sn][i].set(&this->DAG[sn]);

    std::vector<mc::FFVar> constraints;
    mc::FFVar objective = 0.0;
    for (size_t k = 0; k < this->scenario_names.size(); ++k)
        objective += scenarioBlock(this->X[sn], selected_feeds, selected_pools,
                                   contracts[static_cast<int>(this->scenario_names[k])], n1 + static_cast<int>(k) * nss,
                                   static_cast<int>(this->scenario_names[k]), this->probability, constraints);
    std::vector<mc::FFVar> functions{objective};
    functions.insert(functions.end(), constraints.begin(), constraints.end());
    this->F[sn] = functions;
    this->full_model_built = true;
}

Ipopt::SmartPtr<STModel> PoolingContract::clone() {
    Ipopt::SmartPtr<PoolingContract> copy = new PoolingContract();
    copy->branching_strategy = this->branching_strategy;
    copy->scale_ = this->scale_;
    copy->scenario_name = this->scenario_name;
    copy->first_stage_IX = this->first_stage_IX;
    copy->second_stage_IX = this->second_stage_IX;
    copy->scenario_names = this->scenario_names;
    copy->probability = this->probability;
    copy->selected_feeds = this->selected_feeds;
    copy->selected_pools = this->selected_pools;
    copy->contracts = this->contracts;
    copy->first_stage_map = this->first_stage_map;
    copy->second_stage_map = this->second_stage_map;
    copy->clearDAG();
    if (this->full_model_built) {
        copy->buildFullModelDAG();
    } else {
        copy->buildDAG();
    }
    return copy;
}
