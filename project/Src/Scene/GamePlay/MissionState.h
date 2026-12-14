#pragma once

// Mission phase behavior is handled by the active state.
class MissionState {
public:
	enum class Phase { Title, Playing, Clear, GameOver };
	static constexpr int kTargetCount = 5;
	static constexpr int kMaxHealth = 3;
	static constexpr int kTimeLimitFrames = 90 * 60;

private:
	class State;
	static const State& TitleStateInstance();
	static const State& PlayingStateInstance();
	static const State& ClearStateInstance();
	static const State& GameOverStateInstance();
	const State* state_ = nullptr;
	int health_ = kMaxHealth;
	int defeated_ = 0;
	int frames_ = 0;
	int invincibleFrames_ = 0;

	class State {
	public:
		virtual ~State() = default;
		virtual Phase GetPhase() const = 0;
		virtual void Tick(MissionState&) const {}
		virtual void Damage(MissionState&) const {}
		virtual void DefeatEnemy(MissionState&) const {}
		virtual void Resolve(MissionState&) const {}
	};

	class TitleState final : public State {
	public:
		Phase GetPhase() const override { return Phase::Title; }
	};

	class PlayingState final : public State {
	public:
		Phase GetPhase() const override { return Phase::Playing; }
		void Tick(MissionState& mission) const override {
			++mission.frames_;
			if (mission.invincibleFrames_ > 0) {
				--mission.invincibleFrames_;
			}
		}
		void Damage(MissionState& mission) const override {
			if (mission.invincibleFrames_ == 0 && mission.health_ > 0) {
				--mission.health_;
				mission.invincibleFrames_ = 60;
			}
		}
		void DefeatEnemy(MissionState& mission) const override {
			++mission.defeated_;
		}
		void Resolve(MissionState& mission) const override {
			if (mission.health_ <= 0) {
				mission.state_ = &MissionState::GameOverStateInstance();
			} else if (mission.defeated_ >= MissionState::kTargetCount) {
				mission.state_ = &MissionState::ClearStateInstance();
			} else if (mission.frames_ >= MissionState::kTimeLimitFrames) {
				mission.state_ = &MissionState::GameOverStateInstance();
			}
		}
	};

	class ClearState final : public State {
	public:
		Phase GetPhase() const override { return Phase::Clear; }
	};

	class GameOverState final : public State {
	public:
		Phase GetPhase() const override { return Phase::GameOver; }
	};

public:
	MissionState() : state_(&TitleStateInstance()) {}

	void Start() {
		health_ = kMaxHealth;
		defeated_ = 0;
		frames_ = 0;
		invincibleFrames_ = 0;
		state_ = &PlayingStateInstance();
	}
	void ReturnToTitle() { state_ = &TitleStateInstance(); }
	void Tick() { state_->Tick(*this); }
	void Damage() { state_->Damage(*this); }
	void DefeatEnemy() { state_->DefeatEnemy(*this); }
	void Resolve() { state_->Resolve(*this); }
	Phase GetPhase() const { return state_->GetPhase(); }
	int GetHealth() const { return health_; }
	int GetDefeated() const { return defeated_; }
	int GetRemainingSeconds() const {
		const int remaining = kTimeLimitFrames - frames_;
		return remaining > 0 ? (remaining + 59) / 60 : 0;
	}
	bool IsInvincible() const { return invincibleFrames_ > 0; }
};

inline const MissionState::State& MissionState::TitleStateInstance() {
	static const TitleState state;
	return state;
}

inline const MissionState::State& MissionState::PlayingStateInstance() {
	static const PlayingState state;
	return state;
}

inline const MissionState::State& MissionState::ClearStateInstance() {
	static const ClearState state;
	return state;
}

inline const MissionState::State& MissionState::GameOverStateInstance() {
	static const GameOverState state;
	return state;
}
