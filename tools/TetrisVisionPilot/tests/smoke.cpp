#define wWinMain TetrisVisionPilot_WindowEntry
#include "../main.cpp"
#undef wWinMain

#include <iostream>

int main() {
    try {
        InitShapes();
        const std::array<std::pair<char, std::size_t>, 7> expected{{
            {'I', 2}, {'O', 1}, {'T', 4}, {'S', 2}, {'Z', 2}, {'J', 4}, {'L', 4}
        }};
        if (g_rotations.size() != expected.size()) return 10;
        for (const auto& item : expected) {
            const auto it = g_rotations.find(item.first);
            if (it == g_rotations.end() || it->second.size() != item.second) return 11;
        }

        Board empty{};
        PolicyTrainer trainer;
        std::mt19937 rng(20261209);
        for (const auto& item : expected) {
            const auto candidates = EnumerateActions(empty, item.first);
            if (candidates.empty()) return 20;
            PolicyDecision decision{};
            if (!ChoosePolicyAction(empty, item.first, trainer, 0.0, 0.8, rng, decision)) return 21;
            if (decision.move.rotation < 0 ||
                decision.move.rotation >= static_cast<int>(g_rotations.at(item.first).size())) return 22;
            if (decision.move.x < 0 || decision.move.x >= COLS) return 23;
        }

        TrainingExperience baseline{};
        baseline.gradient[0] = 1.0;
        trainer.AddExperience(baseline);
        double advantage = 0.0;
        std::size_t samples = 0;
        std::wstring message;
        if (!trainer.SubmitScore(1200, 0.08, advantage, samples, message)) return 30;
        if (trainer.Snapshot().games != 1 || trainer.Snapshot().pendingActions != 0) return 31;
        const double initialWeight = trainer.GetWeights()[0];

        TrainingExperience reward{};
        reward.gradient[0] = 1.0;
        trainer.AddExperience(reward);
        if (!trainer.SubmitScore(3000, 0.08, advantage, samples, message)) return 32;
        const auto snapshot = trainer.Snapshot();
        if (snapshot.games != 2 || snapshot.pendingActions != 0 || !(snapshot.weights[0] > initialWeight))
            return 33;

        std::cout << "Tetris Vision Pilot smoke test passed: 7 tetrominoes, "
                     "placement enumeration, policy selection and score update.\n";
        return 0;
    } catch (...) {
        return 99;
    }
}
