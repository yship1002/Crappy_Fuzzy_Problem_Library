#include "CrudeSelection.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

// Port of NSPLIB crude_selection.py (data.dat). Constraint and variable names follow the Pyomo model.
// All functions in F[1..] are of the form g <= 0, an equality is pushed as g and -g.

namespace {

constexpr int NC = 10;      // crudes
constexpr int NS_MAX = 5;   // scenarios in the data

// ---- scalars ----
const double Desulphurisation_capacity = 125;
const double CDU_capacity = 700;
const double Reformer95_lower = 5;
const double Reformer_capacity = 65;
const double Cracker_capacity = 175;
const double GranularityOfBarrels = 5000;
const double LG_sale = 561.6;
const double LN_sale = 1003;
const double HF_sale = 637;
const double ES95_sale = 1194;
const double PG98_sale = 1231;
const double JET_sale = 923;
const double AGO_sale = 907;
const double CGO_density = 0.95;
const double Mogas_viscosity = 12.2;
const double AGO_viscosity = 11.65;
const double Mogas_Sulphur = 2.1;
const double AGO_sulphur = 1.68;
const double Isomerisation_cost = 6;
const double Reformer95_cost = 2.7;
const double Reformer100_cost = 3.2;
const double Cracker_Mogas_cost = 3.2;
const double Cracker_AGO_cost = 3;
const double Barrel_lower_bound = 100000;
const double Barrel_upper_bound = 1500000;
const double Sulphur_spec = 0.0015;
const double Desulphurisation_CGO_cost = ((Mogas_Sulphur * 109.0909 + 365.4546) / 1000) * (0.85 / 0.159) / CGO_density;

// ---- tables (0-based: [i-1][j-1] is the data.dat entry (i, j)) ----
const double Reformer_fraction[2][6] = {
    {0.08, 0.09, 0.83, 0, 0.019, 2.7},
    {0.09, 0.12, 0, 0.79, 0.026, 3.2}};
const double Cracker_fraction[2][6] = {
    {0.015, 0.053, 0.436, 0.446, 0.007, 3.2},
    {0.012, 0.046, 0.381, 0.511, 0.007, 3.0}};
const double Desulphurisation_fraction[NC][4] = {
    {0.98, 0.02, 0.02, 0}, {0.98, 0.02, 0.02, 0}, {0.98, 0.02, 0.02, 0}, {0.98, 0.02, 0.02, 0},
    {0.98, 0.02, 0.02, 0}, {0.97, 0.03, 0.02, 0}, {0.97, 0.03, 0.02, 0}, {0.96, 0.04, 0.02, 0},
    {0.98, 0.02, 0.02, 0}, {0.96, 0.04, 0.02, 0}};
const double JPF_fraction[3][2] = {{0.05, 0.035}, {0.10, 0.065}, {0.85, 0.900}};
const double Crude_yield[NC][8] = {
    {0.002, 0.0091, 0.0698, 0.1598, 0.1003, 0.2876, 0.2682, 0.1032},
    {0.002, 0.0089, 0.048, 0.0959, 0.0796, 0.2249, 0.2735, 0.2672},
    {0.002, 0.008, 0.061, 0.1206, 0.0861, 0.2414, 0.2646, 0.2163},
    {0.004, 0.02, 0.0851, 0.1532, 0.0947, 0.2539, 0.2535, 0.1356},
    {0.002, 0.0115, 0.0543, 0.1026, 0.0765, 0.2286, 0.2695, 0.255},
    {0.001, 0.0064, 0.0246, 0.0607, 0.0518, 0.19, 0.2932, 0.3723},
    {0.002, 0.0155, 0.0945, 0.1661, 0.116, 0.2656, 0.2317, 0.1086},
    {0.0029, 0.013, 0.0652, 0.1196, 0.0838, 0.2127, 0.2408, 0.262},
    {0.004, 0.0157, 0.0749, 0.1267, 0.0915, 0.2353, 0.251, 0.2009},
    {0.004, 0.0107, 0.0604, 0.1123, 0.0784, 0.2092, 0.2491, 0.2759}};
const double LG_parameters[3][5] = {
    {4.3, 4.28, 4.36, 4.21, 4.22},
    {93.0, 92.5, 93.6, 92.7, 93.9},
    {90.0, 89.6, 90.9, 89.0, 90.2}};
const double Isomerisation_fraction[4] = {0.03, 0.97, 0.04, 6.0};
const double Desulphurisation_fraction2[4] = {0.96, 0.04, 0.02, 20.0};
const double Crude_density[NC] = {0.8441, 0.891, 0.8441, 0.8369, 0.8829, 0.9315, 0.8252, 0.8745, 0.857, 0.8817};
const double Crude_price[NC] = {115.0, 107.5, 109.7, 110.7, 108.4, 101.6, 114.3, 101.3, 109.4, 104.09};
const double Demand_quantity[7] = {5.0, 0.0, 0.0, 100.0, 100.0, 0.0, 0.0};
const double Density_PG98_input[6] = {0.58, 0.665, 0.65, 0.77, 0.8, 0.75};
const double RON[6] = {0.0, 91.0, 71.0, 95.0, 100.0, 93.0};
const double MON[6] = {0.0, 86.0, 68.0, 86.0, 91.0, 82.0};
const double VP[6] = {0.0, 0.4, 0.8, 0.5, 0.5, 0.65};
const double HFO_density[NC] = {0.9385, 0.9682, 0.9423, 0.9433, 0.9652, 0.9727, 0.947, 0.9799, 0.9562, 0.9685};
const double GO_density[NC] = {0.8506, 0.859, 0.8413, 0.845, 0.8573, 0.8688, 0.8404, 0.8467, 0.8477, 0.8558};
const double Viscosity_HF1[NC] = {32.5, 69.6, 38.2, 42.7, 86.5, 75.5, 42.3, 45.0, 53.5, 55.2};
const double Viscosity_HF3[NC] = {2.52, 2.92, 2.61, 2.56, 2.65, 2.95, 2.5, 2.51, 2.62, 2.67};
const double Sulphur_3_1 = 0.1;
// [crude][scenario]
const double Sulphur_GO_data[NC][NS_MAX] = {
    {0.142088513077039, 0.141118541282429, 0.187121509799093, 0.138170604978298, 0.160119037177764},
    {0.310719599235616, 0.281477552818021, 0.306887871469947, 0.324808881357782, 0.237070843250389},
    {0.16652807856732, 0.16741440642963, 0.147750555914438, 0.132956277603478, 0.179241534916566},
    {0.212905808207417, 0.184276995676455, 0.216077618904068, 0.194502792675285, 0.198547381282052},
    {0.266482491043895, 0.263494796995319, 0.253660826161628, 0.228934729989087, 0.274516556420276},
    {0.76172978360867, 0.692304963412679, 0.685002013445849, 0.745981922602771, 0.631873427540527},
    {0.634362056891616, 0.773320932383037, 0.68715697126829, 0.930200382982935, 0.806307527204965},
    {1.576735109424405, 1.309305562100601, 1.538931836234552, 1.766616103121546, 1.625188062179657},
    {0.291490315101932, 0.306919506227801, 0.324073104940641, 0.333366587927294, 0.369783597954369},
    {1.089348038245218, 1.151557551730689, 1.100321154941514, 1.15534426699118, 1.144253677136521}};
const double VaccuumResidue_data[NC][NS_MAX] = {
    {0.098476746897009, 0.117914428890899, 0.094777581750325, 0.092419309390921, 0.118213633855153},
    {0.254841406932241, 0.275227182331483, 0.295376717751326, 0.272437946676044, 0.29955197236278},
    {0.173170328760428, 0.236554126564275, 0.177664240429431, 0.22195166871298, 0.220937083136309},
    {0.141239119577067, 0.124496284282309, 0.131236523229636, 0.111483940457563, 0.144708783532668},
    {0.255427719783213, 0.253628478519632, 0.228221555314528, 0.242592773579144, 0.237201293280314},
    {0.44104440064998, 0.414977511926427, 0.349226110581922, 0.341326361986696, 0.376551360490621},
    {0.112523799680884, 0.096313256035774, 0.103454097062942, 0.1241697102559, 0.104329719484758},
    {0.276969737693296, 0.289686439323075, 0.205819359076627, 0.287409969852358, 0.25620529449009},
    {0.189320400668474, 0.205015116160727, 0.177501118103415, 0.206129072970268, 0.193152661395673},
    {0.22611605358976, 0.264009751721092, 0.280661872199777, 0.24555463755195, 0.273551035003146}};

// ---- derived parameters (c, w 1-based, s 0-based) ----
double BarrelToKT(int c) { return (GranularityOfBarrels / 6.29) * (Crude_density[c - 1] / 1000); }
double Crude_lower_bound(int c) { return (Barrel_lower_bound / GranularityOfBarrels) * BarrelToKT(c); }
double Crude_upper_bound(int c) { return (Barrel_upper_bound / GranularityOfBarrels) * BarrelToKT(c); }
double Crude_yield_data(int c, int w, int s) {
    if (w == 8) return VaccuumResidue_data[c - 1][s];
    return Crude_yield[c - 1][w - 1] / (1 - Crude_yield[c - 1][7]) * (1 - VaccuumResidue_data[c - 1][s]);
}
double Desulphurisation_cost(int c, int s) {
    return ((Sulphur_GO_data[c - 1][s] * 109.0909 + 365.4546) / 1000) * (0.85 / 0.159) / GO_density[c - 1];
}
double Sulphur_2(int c, int s) { return Sulphur_GO_data[c - 1][s] * 0.005; }

// ---- second stage layout (offsets inside one scenario block) ----
enum Scalar {
    R95 = 0, R100, CRM, CRA, ISO, DESCGO, LGP, LNP, HF2, VPG98, VES95, VHF,
    BLIN_CDU_LG = 12,      // [4]
    BLIN_R95_LG = 16,      // [4]
    BLIN_R100_LG = 20,     // [4]
    BLIN_MOGAS_LG = 24,    // [4]
    BLIN_AGO_LG = 28,      // [4]
    BLIN_CR_MOGAS = 32,    // [3]
    BLIN_CR_AGO = 35,      // [3]
    BURN = 38,             // [3]
    PG98 = 41,             // [6]
    ES95 = 47,             // [6]
    AGO3 = 53,             // [3]
    JPF = 56,              // [2]
    FRAC_LG = 58,          // [5]
    FRAC_CGO = 63,         // [2]
    PER_CRUDE = 65         // then DES1, AGO1, AGO2, HF1, HF3, each [n selected crudes]
};
int secondStageCount(int n) { return PER_CRUDE + 5 * n; }

void addEq(std::vector<mc::FFVar>& cons, const mc::FFVar& e) { cons.push_back(e); cons.push_back(-e); }
void addLE(std::vector<mc::FFVar>& cons, const mc::FFVar& e) { cons.push_back(e); }       // e <= 0
void addGE(std::vector<mc::FFVar>& cons, const mc::FFVar& e) { cons.push_back(-e); }      // e >= 0

void firstStageConstraints(std::vector<mc::FFVar>& v, int n, std::vector<mc::FFVar>& cons) {
    // con_CDU_capacity_bound; con_Crude_selection / con_Crude_bound are the variable bounds
    mc::FFVar total = v[0];
    for (int k = 1; k < n; ++k) total += v[k];
    addLE(cons, total - CDU_capacity);
}

/// Constraints of scenario s (0-based) for the second stage block starting at column ss. Returns the scenario objective.
mc::FFVar scenarioBlock(std::vector<mc::FFVar>& v, const std::vector<int>& sel, int ss, int s, double prob,
                        std::vector<mc::FFVar>& cons) {
    const int n = static_cast<int>(sel.size());
    auto V = [&](int k) -> mc::FFVar& { return v[ss + k]; };
    auto q = [&](int k) -> mc::FFVar& { return v[k]; };                       // crudeQuantity[sel[k]]
    auto DES1 = [&](int k) -> mc::FFVar& { return v[ss + PER_CRUDE + k]; };
    auto AGO1 = [&](int k) -> mc::FFVar& { return v[ss + PER_CRUDE + n + k]; };
    auto AGO2 = [&](int k) -> mc::FFVar& { return v[ss + PER_CRUDE + 2 * n + k]; };
    auto HF1 = [&](int k) -> mc::FFVar& { return v[ss + PER_CRUDE + 3 * n + k]; };
    auto HF3 = [&](int k) -> mc::FFVar& { return v[ss + PER_CRUDE + 4 * n + k]; };
    auto yieldSum = [&](int w) {   // sum_c Crude_yield_data[c,w,s] * crudeQuantity[c]
        mc::FFVar e = Crude_yield_data(sel[0], w, s) * q(0);
        for (int k = 1; k < n; ++k) e += Crude_yield_data(sel[k], w, s) * q(k);
        return e;
    };
    auto sumRange = [&](int start, int len) {
        mc::FFVar e = V(start);
        for (int i = 1; i < len; ++i) e += V(start + i);
        return e;
    };
    // the 5 LG pools in LG_IN order: CDU, Reformer95, Reformer100, Mogas, AGO
    const int lgBlin[5] = {BLIN_CDU_LG, BLIN_R95_LG, BLIN_R100_LG, BLIN_MOGAS_LG, BLIN_AGO_LG};
    auto lgProp = [&](int prop, int out) {   // sum_j LG_parameters[prop,j] * blin_j[out] / Density_PG98_input[1]
        mc::FFVar e = (LG_parameters[prop - 1][0] / Density_PG98_input[0]) * V(lgBlin[0] + out - 1);
        for (int j = 1; j < 5; ++j) e += (LG_parameters[prop - 1][j] / Density_PG98_input[0]) * V(lgBlin[j] + out - 1);
        return e;
    };
    auto lgSens = [&](int out) {   // sum_j (LG_parameters[2,j]-LG_parameters[3,j]) * blin_j[out] / Density_PG98_input[1]
        mc::FFVar e = ((LG_parameters[1][0] - LG_parameters[2][0]) / Density_PG98_input[0]) * V(lgBlin[0] + out - 1);
        for (int j = 1; j < 5; ++j)
            e += ((LG_parameters[1][j] - LG_parameters[2][j]) / Density_PG98_input[0]) * V(lgBlin[j] + out - 1);
        return e;
    };
    auto blend = [&](int start, const double* coef) {   // sum_i coef[i] * flow[i] / Density_PG98_input[i]
        mc::FFVar e = (coef[0] / Density_PG98_input[0]) * V(start);
        for (int i = 1; i < 6; ++i) e += (coef[i] / Density_PG98_input[i]) * V(start + i);
        return e;
    };
    const double ones[6] = {1, 1, 1, 1, 1, 1};
    double sens[6];
    for (int i = 0; i < 6; ++i) sens[i] = RON[i] - MON[i];

    // con_Desulphurisation_capacity_bound
    {
        mc::FFVar e = V(DESCGO);
        for (int k = 0; k < n; ++k) e += DES1(k);
        addLE(cons, e - Desulphurisation_capacity);
    }
    // con_Mass_balance1
    {
        mc::FFVar e = Reformer_fraction[0][0] * V(R95) + Reformer_fraction[1][0] * V(R100)
                    + Cracker_fraction[0][0] * V(CRM) + Cracker_fraction[1][0] * V(CRA)
                    + Isomerisation_fraction[0] * V(ISO) + Desulphurisation_fraction2[1] * V(DESCGO)
                    - V(BURN + 0) + yieldSum(1);
        for (int k = 0; k < n; ++k) e += Desulphurisation_fraction[sel[k] - 1][1] * DES1(k);
        addEq(cons, e);
    }
    // con_Mass_balance2
    addEq(cons, Reformer_fraction[0][1] * V(R95) + Reformer_fraction[1][1] * V(R100)
              + Cracker_fraction[0][1] * V(CRM) + Cracker_fraction[1][1] * V(CRA)
              - V(LGP) - V(PG98 + 0) - V(ES95 + 0) - V(BURN + 1) + yieldSum(2));
    // con_Mass_balance3
    addEq(cons, -V(LNP) - V(BURN + 2) - V(PG98 + 2) - V(ES95 + 2) - V(ISO)
              - JPF_fraction[0][0] * V(JPF + 0) - JPF_fraction[0][1] * V(JPF + 1) + yieldSum(3));
    // con_Mass_balance4
    addEq(cons, -JPF_fraction[1][0] * V(JPF + 0) - JPF_fraction[1][1] * V(JPF + 1)
              - V(R95) - V(R100) + yieldSum(4));
    // con_Mass_balance5
    addEq(cons, -JPF_fraction[2][0] * V(JPF + 0) - JPF_fraction[2][1] * V(JPF + 1)
              - V(AGO3 + 0) + yieldSum(5));
    // con_Mass_balance7
    addEq(cons, -V(CRM) - V(CRA) + yieldSum(7));
    for (int k = 0; k < n; ++k) {
        const int c = sel[k];
        // con_GO_balance
        addEq(cons, -AGO1(k) - DES1(k) - HF3(k) + Crude_yield_data(c, 6, s) * q(k));
        // con_VR_balance
        addEq(cons, Crude_yield_data(c, 8, s) * q(k) - HF1(k));
        // con_Desulphurisation_balance
        addEq(cons, Desulphurisation_fraction[c - 1][0] * DES1(k) - AGO2(k));
    }
    // con_Reformer95_balance, con_Reformer100_balance
    addEq(cons, Reformer_fraction[0][2] * V(R95) + Reformer_fraction[1][2] * V(R100) - V(PG98 + 3) - V(ES95 + 3));
    addEq(cons, Reformer_fraction[0][3] * V(R95) + Reformer_fraction[1][3] * V(R100) - V(PG98 + 4) - V(ES95 + 4));
    // con_Isomerisation_balance
    addEq(cons, Isomerisation_fraction[1] * V(ISO) - V(PG98 + 1) - V(ES95 + 1));
    // con_CN_balance
    addEq(cons, Cracker_fraction[0][2] * V(CRM) + Cracker_fraction[1][2] * V(CRA) - V(PG98 + 5) - V(ES95 + 5));
    // con_CGO_balance
    addEq(cons, Cracker_fraction[0][3] * V(CRM) + Cracker_fraction[1][3] * V(CRA) - V(DESCGO) - V(HF2) - V(AGO3 + 1));
    // con_Desulphurisation_CGO_balance
    addEq(cons, Desulphurisation_fraction2[0] * V(DESCGO) - V(AGO3 + 2));
    // con_Demand_constraint1..7 (flow_Import = 0)
    addGE(cons, sumRange(PG98, 6) - Demand_quantity[0]);
    addGE(cons, sumRange(ES95, 6) - Demand_quantity[1]);
    addGE(cons, sumRange(JPF, 2) - Demand_quantity[2]);
    {
        mc::FFVar e = sumRange(AGO3, 3);
        for (int k = 0; k < n; ++k) e += AGO1(k) + AGO2(k);
        addGE(cons, e - Demand_quantity[3]);
    }
    {
        mc::FFVar e = V(HF2);
        for (int k = 0; k < n; ++k) e += HF1(k) + HF3(k);
        addGE(cons, e - Demand_quantity[4]);
    }
    addGE(cons, V(LGP) - Demand_quantity[5]);
    addGE(cons, V(LNP) - Demand_quantity[6]);
    // con_PG98_volume_def, con_ES95_volume_def
    addEq(cons, blend(PG98, ones) - V(VPG98));
    addEq(cons, blend(ES95, ones) - V(VES95));
    // con_Butane95_constraint, con_Butane98_constraint
    addLE(cons, (1.0 / Density_PG98_input[0]) * V(ES95 + 0) - 0.05 * V(VES95));
    addLE(cons, (1.0 / Density_PG98_input[0]) * V(PG98 + 0) - 0.05 * V(VPG98));
    // con_blincon_*_LG{1..4}: blin_j[out] = fraction_LG[j] * {ES95[1], PG98[1], Burn[2], LG_producing}[out]
    {
        const int streams[4] = {ES95 + 0, PG98 + 0, BURN + 1, LGP};
        for (int j = 0; j < 5; ++j)
            for (int o = 0; o < 4; ++o)
                addEq(cons, V(lgBlin[j] + o) - V(FRAC_LG + j) * V(streams[o]));
    }
    // con_LG_balance, con_Reformer95_LG_balance, con_Reformer100_LG_balance, con_Cracker_Mogas_LG_balance, con_Cracker_AGO_LG_balance
    addEq(cons, sumRange(BLIN_CDU_LG, 4) - yieldSum(2));
    addEq(cons, Reformer_fraction[0][1] * V(R95) - sumRange(BLIN_R95_LG, 4));
    addEq(cons, Reformer_fraction[1][1] * V(R100) - sumRange(BLIN_R100_LG, 4));
    addEq(cons, Cracker_fraction[0][1] * V(CRM) - sumRange(BLIN_MOGAS_LG, 4));
    addEq(cons, Cracker_fraction[1][1] * V(CRA) - sumRange(BLIN_AGO_LG, 4));
    // con_pq_ES95_constraint, con_pq_PG98_constraint, con_pq_burn_constraint, con_pq_demand_constraint
    {
        const int streams[4] = {ES95 + 0, PG98 + 0, BURN + 1, LGP};
        for (int o = 0; o < 4; ++o) {
            mc::FFVar e = V(lgBlin[0] + o);
            for (int j = 1; j < 5; ++j) e += V(lgBlin[j] + o);
            addEq(cons, e - V(streams[o]));
        }
    }
    // con_LG_split_balance
    addEq(cons, sumRange(FRAC_LG, 5) - 1.0);
    // con_VP_ES95_lower / upper
    addGE(cons, -0.45 * V(VES95) + blend(ES95, VP) + lgProp(1, 1));
    addLE(cons, -0.80 * V(VES95) + blend(ES95, VP) + lgProp(1, 1));
    // con_VP_PG98_lower / upper
    addGE(cons, -0.50 * V(VPG98) + blend(PG98, VP) + lgProp(1, 2));
    addLE(cons, -0.86 * V(VPG98) + blend(PG98, VP) + lgProp(1, 2));
    // con_RON_PG98, con_RON_ES95
    addGE(cons, -98.0 * V(VPG98) + blend(PG98, RON) + lgProp(2, 2));
    addGE(cons, -95.0 * V(VES95) + blend(ES95, RON) + lgProp(2, 1));
    // con_Sensitivity_PG98, con_Sensitivity_ES95
    addLE(cons, -10.0 * V(VPG98) + blend(PG98, sens) + lgSens(2));
    addLE(cons, -10.0 * V(VES95) + blend(ES95, sens) + lgSens(1));
    // con_blincon_Cracker_Mogas{1,2,3}, con_blincon_Cracker_AGO{1,2,3}
    {
        const int streams[3] = {AGO3 + 1, HF2, DESCGO};
        for (int o = 0; o < 3; ++o) {
            addEq(cons, V(BLIN_CR_MOGAS + o) - V(FRAC_CGO + 0) * V(streams[o]));
            addEq(cons, V(BLIN_CR_AGO + o) - V(FRAC_CGO + 1) * V(streams[o]));
        }
        // con_Cracker_Mogas_CGO_balance, con_Cracker_AGO_CGO_balance
        addEq(cons, sumRange(BLIN_CR_MOGAS, 3) - Cracker_fraction[0][3] * V(CRM));
        addEq(cons, sumRange(BLIN_CR_AGO, 3) - Cracker_fraction[1][3] * V(CRA));
        // con_CGO_split_balance
        addEq(cons, V(FRAC_CGO + 0) + V(FRAC_CGO + 1) - 1.0);
        // con_pq_AGO_constraint, con_pq_HF_constraint, con_pq_Desulphurisation_constraint
        for (int o = 0; o < 3; ++o)
            addEq(cons, V(BLIN_CR_MOGAS + o) + V(BLIN_CR_AGO + o) - V(streams[o]));
    }
    // con_HF_volume_def
    {
        mc::FFVar e = -V(VHF) + (1.0 / CGO_density) * V(HF2);
        for (int k = 0; k < n; ++k)
            e += (1.0 / HFO_density[sel[k] - 1]) * HF1(k) + (1.0 / GO_density[sel[k] - 1]) * HF3(k);
        addEq(cons, e);
    }
    // con_HF_viscosity_lower / upper
    {
        mc::FFVar e = (Mogas_viscosity / CGO_density) * V(BLIN_CR_MOGAS + 1) + (AGO_viscosity / CGO_density) * V(BLIN_CR_AGO + 1);
        for (int k = 0; k < n; ++k) {
            const int c = sel[k];
            e += (Viscosity_HF1[c - 1] / HFO_density[c - 1]) * HF1(k) + (Viscosity_HF3[c - 1] / GO_density[c - 1]) * HF3(k);
        }
        addGE(cons, e - 30.0 * V(VHF));
        addLE(cons, e - 33.0 * V(VHF));
    }
    // con_AGO_sulphur_balance
    {
        mc::FFVar e = (Sulphur_3_1 - Sulphur_spec) * V(AGO3 + 0)
                    + (AGO_sulphur - Sulphur_spec) * V(BLIN_CR_AGO + 0)
                    + (Mogas_Sulphur - Sulphur_spec) * V(BLIN_CR_MOGAS + 0)
                    + (AGO_sulphur * 0.005) * V(BLIN_CR_AGO + 2)
                    + (Mogas_Sulphur * 0.005) * V(BLIN_CR_MOGAS + 2)
                    - Sulphur_spec * V(AGO3 + 2);
        for (int k = 0; k < n; ++k) {
            const int c = sel[k];
            e += (Sulphur_GO_data[c - 1][s] - Sulphur_spec) * AGO1(k) + (Sulphur_2(c, s) - Sulphur_spec) * AGO2(k);
        }
        addLE(cons, e);
    }
    // con_Refinery_Fuel
    {
        mc::FFVar e = 1.3 * V(BURN + 0) + 1.2 * V(BURN + 1) + 1.1 * V(BURN + 2)
                    - Reformer_fraction[0][4] * V(R95) - Reformer_fraction[1][4] * V(R100)
                    - Cracker_fraction[0][4] * V(CRM) - Cracker_fraction[1][4] * V(CRA)
                    - Isomerisation_fraction[2] * V(ISO) - Desulphurisation_fraction2[2] * V(DESCGO) - 15.2;
        for (int k = 0; k < n; ++k) e += -0.018 * q(k) - Desulphurisation_fraction[sel[k] - 1][2] * DES1(k);
        addGE(cons, e);
    }
    // con_Cracker_capacity_bound, con_Reformer_capacity_bound
    addLE(cons, V(CRM) + V(CRA) - Cracker_capacity);
    addLE(cons, V(R95) + V(R100) - Reformer_capacity);

    // objective of scenario s
    mc::FFVar obj = Cracker_Mogas_cost * V(CRM) + Cracker_AGO_cost * V(CRA)
                  + Reformer95_cost * V(R95) + Reformer100_cost * V(R100)
                  + Isomerisation_cost * V(ISO) + Desulphurisation_CGO_cost * V(DESCGO)
                  - LG_sale * V(LGP) - LN_sale * V(LNP) - HF_sale * V(HF2);
    for (int k = 0; k < n; ++k) {
        const int c = sel[k];
        obj += Desulphurisation_cost(c, s) * DES1(k) - AGO_sale * AGO1(k) - AGO_sale * AGO2(k)
             - HF_sale * HF1(k) - HF_sale * HF3(k)
             + (GranularityOfBarrels / 1000.0 / BarrelToKT(c) * (Crude_price[c - 1] + 1)) * q(k);
    }
    for (int i = 0; i < 6; ++i) obj += -PG98_sale * V(PG98 + i) - ES95_sale * V(ES95 + i);
    for (int i = 0; i < 2; ++i) obj += -JET_sale * V(JPF + i);
    for (int i = 0; i < 3; ++i) obj += -AGO_sale * V(AGO3 + i);
    return prob * obj;
}

} // namespace

CrudeSelection::CrudeSelection(BranchingStrategy branching_strategy, int num_scenarios, std::vector<int> selected)
    : STModel() {
    if (num_scenarios < 1 || num_scenarios > NS_MAX)
        throw std::invalid_argument("CrudeSelection: num_scenarios must be in [1, 5], got " + std::to_string(num_scenarios));
    if (selected.empty()) throw std::invalid_argument("CrudeSelection: select at least one crude");
    std::sort(selected.begin(), selected.end());
    for (size_t k = 0; k < selected.size(); ++k)
        if (selected[k] < 1 || selected[k] > NC || (k > 0 && selected[k] == selected[k - 1]))
            throw std::invalid_argument("CrudeSelection: crude ids must be distinct and in [1, 10]");

    this->branching_strategy = branching_strategy;
    this->selected_crudes = selected;
    for (int s = 0; s < num_scenarios; ++s) this->scenario_names.push_back(static_cast<ScenarioNames>(s));
    this->scenario_name = ScenarioNames::SCENARIO1;
    this->probability = 1.0 / num_scenarios;

    const int n = static_cast<int>(selected.size());
    // first stage: crudeQuantity[c] for the picked crudes, pickCrude[c] = 1
    for (int k = 0; k < n; ++k) {
        const int c = selected[k];
        this->first_stage_IX.push_back(mc::Interval(Crude_lower_bound(c), Crude_upper_bound(c)));
        this->first_stage_map["crudeQuantity[" + std::to_string(c) + "]"] = k;
    }

    // second stage (one scenario block)
    std::vector<mc::Interval> ss(secondStageCount(n));
    auto set = [&](int idx, double lb, double ub, const std::string& name) {
        ss[idx] = mc::Interval(lb, ub);
        this->second_stage_map[name] = idx;
    };
    set(R95, Reformer95_lower, Reformer_capacity, "flow_Reformer95");
    set(R100, 0, Reformer_capacity - Reformer95_lower, "flow_Reformer100");
    set(CRM, 0, Cracker_capacity, "flow_Cracker_Mogas");
    set(CRA, 0, Cracker_capacity, "flow_Cracker_AGO");
    set(ISO, 0, CDU_capacity, "flow_Isomerisation");
    set(DESCGO, 0, Cracker_capacity, "flow_Desulphurisation_CGO");
    set(LGP, 0, CDU_capacity, "flow_LG_producing");
    set(LNP, 0, CDU_capacity, "flow_LN_producing");
    set(HF2, 0, Cracker_capacity, "flow_HF_2");
    set(VPG98, 0, CDU_capacity / Density_PG98_input[0], "volume_PG98");
    set(VES95, 0, CDU_capacity / Density_PG98_input[0], "volume_ES95");
    set(VHF, 0, CDU_capacity / GO_density[6], "volume_HF");
    const char* lgNames[5] = {"blin_CDU_LG", "blin_Reformer95_LG", "blin_Reformer100_LG", "blin_Mogas_LG", "blin_AGO_LG"};
    const int lgStart[5] = {BLIN_CDU_LG, BLIN_R95_LG, BLIN_R100_LG, BLIN_MOGAS_LG, BLIN_AGO_LG};
    for (int j = 0; j < 5; ++j)
        for (int o = 0; o < 4; ++o)
            set(lgStart[j] + o, 0, CDU_capacity, std::string(lgNames[j]) + "[" + std::to_string(o + 1) + "]");
    for (int o = 0; o < 3; ++o) {
        set(BLIN_CR_MOGAS + o, 0, Cracker_capacity, "blin_Cracker_Mogas[" + std::to_string(o + 1) + "]");
        set(BLIN_CR_AGO + o, 0, Cracker_capacity, "blin_Cracker_AGO[" + std::to_string(o + 1) + "]");
        set(BURN + o, 0, CDU_capacity, "flow_Burn[" + std::to_string(o + 1) + "]");
        set(AGO3 + o, 0, o == 0 ? CDU_capacity : Cracker_capacity, "flow_AGO_3[" + std::to_string(o + 1) + "]");
    }
    for (int i = 0; i < 6; ++i) {
        set(PG98 + i, 0, CDU_capacity, "flow_PG98[" + std::to_string(i + 1) + "]");
        set(ES95 + i, 0, CDU_capacity, "flow_ES95[" + std::to_string(i + 1) + "]");
    }
    for (int i = 0; i < 2; ++i) {
        set(JPF + i, 0, CDU_capacity, "flow_JPF[" + std::to_string(i + 1) + "]");
        set(FRAC_CGO + i, 0, 1, "fraction_CGO[" + std::to_string(i + 1) + "]");
    }
    for (int i = 0; i < 5; ++i) set(FRAC_LG + i, 0, 1, "fraction_LG[" + std::to_string(i + 1) + "]");
    for (int k = 0; k < n; ++k) {
        const int c = selected[k];
        const std::string ci = "[" + std::to_string(c) + "]";
        set(PER_CRUDE + k, 0, Desulphurisation_capacity, "flow_Desulphurisation_1" + ci);
        set(PER_CRUDE + n + k, 0, Crude_upper_bound(c), "flow_AGO_1" + ci);
        set(PER_CRUDE + 2 * n + k, 0, Desulphurisation_capacity, "flow_AGO_2" + ci);
        set(PER_CRUDE + 3 * n + k, 0, Crude_upper_bound(c), "flow_HF_1" + ci);
        set(PER_CRUDE + 4 * n + k, 0, Crude_upper_bound(c), "flow_HF_3" + ci);
    }
    this->second_stage_IX = ss;
}

void CrudeSelection::buildDAG() {
    const ScenarioNames sn = this->scenario_name;
    const int n1 = static_cast<int>(this->first_stage_IX.size());
    const int nvars = n1 + static_cast<int>(this->second_stage_IX.size());
    this->X[sn].resize(nvars);
    for (int i = 0; i < nvars; ++i) this->X[sn][i].set(&this->DAG[sn]);
    auto& vars = this->X[sn];

    std::vector<mc::FFVar> constraints;
    firstStageConstraints(vars, n1, constraints);
    mc::FFVar objective = scenarioBlock(vars, this->selected_crudes, n1, static_cast<int>(sn), this->probability, constraints);

    std::vector<mc::FFVar> functions;
    functions.push_back(objective);
    functions.insert(functions.end(), constraints.begin(), constraints.end());
    this->F[sn] = functions;
}

void CrudeSelection::buildFullModelDAG() {
    // second_stage_IX is already the concatenation of all scenario blocks after convertToCentralizedModel()
    const int n1 = static_cast<int>(this->first_stage_IX.size());
    const int nss = secondStageCount(static_cast<int>(this->selected_crudes.size()));
    const int nvars = n1 + static_cast<int>(this->second_stage_IX.size());
    if (static_cast<int>(this->second_stage_IX.size()) != nss * static_cast<int>(this->scenario_names.size()))
        throw std::runtime_error("CrudeSelection::buildFullModelDAG: call convertToCentralizedModel() first");
    const ScenarioNames sn = ScenarioNames::SCENARIO1;
    this->X[sn].resize(nvars);
    for (int i = 0; i < nvars; ++i) this->X[sn][i].set(&this->DAG[sn]);
    auto& vars = this->X[sn];

    std::vector<mc::FFVar> constraints;
    firstStageConstraints(vars, n1, constraints);
    mc::FFVar objective = 0.0;
    for (size_t i = 0; i < this->scenario_names.size(); ++i) {
        const int s = static_cast<int>(this->scenario_names[i]);
        objective += scenarioBlock(vars, this->selected_crudes, n1 + static_cast<int>(i) * nss, s, this->probability, constraints);
    }
    std::vector<mc::FFVar> functions;
    functions.push_back(objective);
    functions.insert(functions.end(), constraints.begin(), constraints.end());
    this->F[sn] = functions;
    this->full_model_built = true;
}

Ipopt::SmartPtr<STModel> CrudeSelection::clone() {
    Ipopt::SmartPtr<CrudeSelection> copy = new CrudeSelection();
    copy->branching_strategy = this->branching_strategy;
    copy->scale_ = this->scale_;
    copy->scenario_name = this->scenario_name;
    copy->first_stage_IX = this->first_stage_IX;
    copy->second_stage_IX = this->second_stage_IX;
    copy->scenario_names = this->scenario_names;
    copy->probability = this->probability;
    copy->selected_crudes = this->selected_crudes;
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
