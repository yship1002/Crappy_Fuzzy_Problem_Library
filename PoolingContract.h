#include "STModel.h"
#include <array>

/**
 * @brief Stochastic pooling problem with contract selection (Li & Grossmann, JOGO 2019, Appendix 1), 3 scenarios.
 * Port of NSPLIB src/instances/pooling_contract_selection (Pyomo, pooling.py), as a continuous NLP.
 *
 * The solver has no integer variables, so every binary is fixed to the known optimum of the MINLP:
 *  - first stage lambda (feed exists) and theta (pool exists) by `selected_feeds` / `selected_pools`
 *    (default {1,2,5} / {1,4}). Feeds and pools not selected have A = 0 / S = 0, so their flows, fractions and
 *    contract variables are 0 and are not variables here.
 *  - second stage contract binaries (uf, ub, ud, ub1, ub2, ud1, ud2) per scenario and selected feed by `contracts`
 *    (default: the Gurobi MINLP optimum for the default feeds/pools). They enter the constraints as constants.
 * The feed to product bypass set Tz is empty in the instance, so there are no z variables.
 *
 * NSPLIB reference (3 scenarios): -1338.247128 (lbd) / -1338.234072 (ubd). With the binaries fixed this NLP has the same
 * optimum (Gurobi: -1338.247128); away from the optimal first stage its recourse is restricted to the fixed contracts.
 */
class PoolingContract : public STModel {
    public:
        static constexpr int NU = 7;   // uf, ub, ud, ub1, ub2, ud1, ud2
        enum Contract { UF = 0, UB, UD, UB1, UB2, UD1, UD2 };

        PoolingContract(BranchingStrategy branching_strategy,
                        std::vector<int> selected_feeds = {1, 2, 5},   // feed ids 1..5 with lambda = 1
                        std::vector<int> selected_pools = {1, 4},      // pool ids 1..4 with theta = 1
                        std::vector<std::vector<std::array<int, NU>>> contracts = {});  // [scenario][feed]; {} = default optimum
        PoolingContract(const PoolingContract& other) = default;
        PoolingContract() = default;

        double probability;   // share of the first stage cost per scenario (1/3, as in pooling.py)
        std::vector<int> selected_feeds, selected_pools;
        std::vector<std::vector<std::array<int, NU>>> contracts;   // fixed contract binaries [scenario][selected feed]

        Ipopt::SmartPtr<STModel> clone() override;
        void buildDAG() override;
        void buildFullModelDAG() override;

        template<class Archive>
        void serialize(Archive& ar) {
            CEREAL_NVP(first_stage_IX), CEREAL_NVP(second_stage_IX);
        }
};
