#pragma once
#include "ModelManager.h"
#include "ImGuiManager.h"
#include "TextureManager.h"
#include "Input.h"
#include "Object3DManager.h"
#include "Object3D.h"
#include "SpriteManager.h"
#include "Camera.h"
#include "RailCamera.h"
#include <array>
#include <vector>
#include <unordered_map>
#include <memory>
#include <cstdint>
#include "BaseScene.h"
#include "Animation.h"
#include "Skeleton.h"
#include "SkinningCompute.h"
#include "Player.h"
#include "EnemySpawnController.h"
#include "Skydome.h"
#include "Projectile.h"
#include "NormalProjectile.h"
#include "HomingProjectile.h"
#include "Reticle3D.h"
#include "GameUi.h"
#include "Collider.h"
#include "MissionState.h"

class WinApp;
class GraphicsDevice;
class RenderTexture;
class ProjectilePool;

class GamePlayScene : public BaseScene
{
public:
	enum class Preview { None, GameOver };
	explicit GamePlayScene(Preview preview = Preview::None);
	~GamePlayScene() override;

	void Initialize(WinApp* winApp, GraphicsDevice* graphicsDevice)override;
	void Update()override;
	void Draw()override;
	void Finalize()override;

private:
	MissionState mission_;
	Preview preview_;
	std::unique_ptr<GameUi> gameUi_;
	std::unique_ptr<Sprite> startEffectSprite_;
	std::unique_ptr<Sprite> startHeadingSprite_;
	std::unique_ptr<Sprite> startObjectiveSprite_;
	std::unique_ptr<Sprite> gameOverTitleSprite_;
	std::unique_ptr<Sprite> gameOverReasonSprite_;
	bool showDebug_ = false;
	int shotCooldown_ = 0;
	static constexpr int kMuzzleFlashFrames = 6;
	static constexpr int kImpactFrames = 24;
	static constexpr int kDefeatMessageFrames = 42;
	static constexpr int kClearEffectFrames = 132;
	struct CombatImpact {
		Vector3 position;
		int frame;
	};
	Vector3 muzzleFlashPosition_{};
	int muzzleFlashFrame_ = -kMuzzleFlashFrames;
	std::vector<CombatImpact> combatImpacts_;
	struct ProjectileEffect {
		Vector3 position;
		int frame;
		ProjectileOwner owner;
		bool burst;
	};
	static constexpr int kProjectileEffectFrames = 18;
	std::vector<ProjectileEffect> projectileEffects_;
	void DrawProjectileEffects();
	int uiFrames_ = 0;
	static constexpr int kCountdownFrames = 3 * 60;
	static constexpr int kStartBannerFrames = 36;
	int startFrames_ = 0;
	static constexpr int kGameOverEffectFrames = 150;
	int gameOverFrames_ = 0;
	Vector3 crashStartPosition_{};
	Vector3 crashStartRotation_{};
	void UpdateCrashEffect();
	void DrawGameOverEffect();
	void DrawClearEffect();
	void StartMission();
	void DrawStartEffect();
	void DrawGameUi();
	void DrawCombatFeedback();
	std::unique_ptr<Input> input_ = nullptr;

	std::unique_ptr<Object3DManager> object3DManager_ = nullptr;
	std::unique_ptr<SpriteManager> spriteManager_ = nullptr;
	std::unique_ptr<Player> player_;
	std::unique_ptr<EnemySpawnController> enemySpawnController_;

	std::unique_ptr<Camera> camera_ = nullptr;
	std::unique_ptr<RailCamera> railCamera_;
	Vector2 railPlayerOffset_ = { 0.0f, 0.0f };
	std::unique_ptr<Skydome> skydome_;
	std::vector<std::unique_ptr<Object3D>> scenery_;
	std::vector<Collider> sceneryColliders_;
	std::array<std::unique_ptr<Sprite>, 6> windStreaks_;
	int boostFrames_ = 0;
	int rollFrames_ = 0;
	float rollDirection_ = 0.0f;
	float rollAngle_ = 0.0f;
	void InitializeScenery();
	void InitializeWind();
	void UpdateWind();
	std::unique_ptr<ProjectilePool> projectilePool_;
	std::vector<Projectile*> playerBullets_;
	std::vector<Projectile*> enemyBullets_;
	std::unique_ptr<Reticle3D> reticle3D_;
	std::vector<const Enemy*> lockOnTargets_;
	std::unordered_map<const Enemy*, int> lockAimFrames_;
	int enemyBulletTimer_ = 0;
	/*Object3D* object3D_ = nullptr;
	Object3D* object3D_2_ = nullptr;*/
	std::vector<std::unique_ptr<Sprite>> sprites_;

	int selected_ = 0;
	bool isPlayerEnemyColliding_ = false;


	WinApp* winApp_ = nullptr;
	GraphicsDevice* graphicsDevice_ = nullptr;

	std::unique_ptr<RenderTexture> renderTexture_;
	Sprite* postProcessSprite_ = nullptr;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> copyRootSignature_;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> copyPipelineState_;

	Animation animation_;
	SkinCluster skinCluster_;
	Skeleton skeleton_;
	float animationTime_ = 0.0f;

	std::unique_ptr<SkinningCompute> skinningCompute_;
	uint32_t skinningVertexCount_ = 0;

	void UpdateFollowCamera();
	void SpawnPlayerBullet();
	void SpawnEnemyBullet();
	void UpdateProjectiles();
	void CheckProjectileCollisions();
};
