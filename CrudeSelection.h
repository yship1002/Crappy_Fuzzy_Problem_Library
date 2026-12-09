#include "STModel.h"

/**
 * @brief Crude selection / refinery planning (Li & Grossmann, JOGO 2019; Yang et al., AIChE J 2016).
 * Port of NSPLIB src/instances/crude_selection (Pyomo), 5 scenarios on the vacuum residue yield and gas oil sulphur.
 *
 * The solver has no integer variables, so the binaries pickCrude are fixed by `selected_crudes`
 * (default {2,3,4,8,10}, the optimal choice for 5 scenarios). For a picked crude c the first stage variable
 * crudeQuantity[c] lies in [Crude_lower_bound[c], Crude_upper_bound[c]]; a crude that is not picked has
 * crudeQuantity = 0, which forces all of its per crude flows to 0, so neither appears as a variable.
 * flow_Import has upper bound 0 for every product and is dropped too.
 *
 * Reference (NSPLIB, 5 scenarios): optimal objective -18351.055 (lbd) / -18350.090 (ubd).
 */
class CrudeSelection : public STModel {
    public:
        CrudeSelection(BranchingStrategy branching_strategy, int num_scenarios = 5,
                       std::vector<int> selected_crudes = {2, 3, 4, 8, 10}); // num_scenarios 1..5, crudes 1..10
        CrudeSelection(const CrudeSelection& other) = default;
        CrudeSelection() = default;

        double probability;
        std::vector<int> selected_crudes; // 1-based crude ids, first stage variable k is crudeQuantity[selected_crudes[k]]

        Ipopt::SmartPtr<STModel> clone() override;
        void buildDAG() override;
        void buildFullModelDAG() override;

        template<class Archive>
        void serialize(Archive& ar) {
            CEREAL_NVP(first_stage_IX), CEREAL_NVP(second_stage_IX);
        }
};
