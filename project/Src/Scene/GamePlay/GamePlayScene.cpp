#include "GamePlayScene.h"
#include <optional>
#include "SceneManager.h"
#include "ClearScene.h"
#include "GameOverScene.h"
#include "SrvManager.h"
#include "RenderTexture.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>
#include <typeinfo>
#include <utility>

class ProjectilePool {
public:
	template <typename T, typename Initialize>
	T* Acquire(Initialize&& initialize)
	{
		for (const auto& projectile : projectiles_) {
			if (!projectile->IsActive() && typeid(*projectile) == typeid(T)) {
				auto* reusable = static_cast<T*>(projectile.get());
				initialize(*reusable);
				return reusable;
			}
		}

		auto projectile = std::make_unique<T>();
		T* result = projectile.get();
		projectiles_.push_back(std::move(projectile));
		initialize(*result);
		return result;
	}

	void Reset()
	{
		for (const auto& projectile : projectiles_) {
			projectile->Deactivate();
		}
	}

private:
	std::vector<std::unique_ptr<Projectile>> projectiles_;
};

namespace
{
	constexpr int kLockAimFrames = 21;
	constexpr float kRailSpeed = 1.0f / (75.0f * 60.0f);
	constexpr int kBoostFrames = 45;
	constexpr float kBoostMultiplier = 1.75f;
	constexpr int kRollFrames = 30;

	float RollProgress(int frames)
	{
		const float t = 1.0f - float(frames) / float(kRollFrames);
		return t * t * (3.0f - 2.0f * t);
	}

	bool ProjectToScreen(const Matrix4x4& vp, const Vector3& position, Vector2& screen, float* depth = nullptr)
	{
		const float w = position.x * vp.m[0][3] + position.y * vp.m[1][3] + position.z * vp.m[2][3] + vp.m[3][3];
		if (w <= 0.0f) { return false; }
		const float z = (position.x * vp.m[0][2] + position.y * vp.m[1][2] + position.z * vp.m[2][2] + vp.m[3][2]) / w;
		if (z < 0.0f || z > 1.0f) { return false; }
		if (depth) { *depth = z; }
		const float x = (position.x * vp.m[0][0] + position.y * vp.m[1][0] + position.z * vp.m[2][0] + vp.m[3][0]) / w;
		const float y = (position.x * vp.m[0][1] + position.y * vp.m[1][1] + position.z * vp.m[2][1] + vp.m[3][1]) / w;
		screen = {(x + 1.0f) * 640.0f, (1.0f - y) * 360.0f};
		return true;
	}
}

void GamePlayScene::Initialize(WinApp* winApp, GraphicsDevice* graphicsDevice)
{
	winApp_ = winApp;
	graphicsDevice_ = graphicsDevice;
	projectilePool_ = std::make_unique<ProjectilePool>();

	// 3Dモデルマネジャの初期化
	ModelManager::GetInstance()->LoadModel("player/player.obj");
	ModelManager::GetInstance()->LoadModel("enemy/enemy.obj");

	input_ = std::make_unique<Input>();
	input_->Initialize(winApp_);
	input_->Update();


	camera_ = std::make_unique<Camera>();
	camera_->SetTranslate({ 0.0f, 3.0f, -7.0f });
	camera_->SetRotate({ 0.35f, 0.0f, 0.0f });
	camera_->SetFovY(0.75f);
	camera_->SetFarClip(1000.0f);
	camera_->Update();

	// Catmull-Rom補間による三次曲線レールカメラ。
	// ゲーム開始時からレールに沿って自動で進む。
	railCamera_ = std::make_unique<RailCamera>();
	// Cover 270 world units in 75 seconds.
	railCamera_->Initialize(camera_.get(), {
		{ 0.0f, 0.0f, -45.0f },
		{ 0.0f, 0.0f,   0.0f },
		{ 2.0f, 0.5f,  45.0f },
		{ 5.0f, 1.0f,  90.0f },
		{ 0.0f, 1.5f, 135.0f },
		{-5.0f, 1.0f, 180.0f },
		{-2.0f, 0.5f, 225.0f },
		{ 0.0f, 0.0f, 270.0f },
		{ 0.0f, 0.0f, 315.0f }
	});
	railCamera_->SetSpeed(kRailSpeed);
	railCamera_->SetLoop(false);
	railCamera_->SetActive(true);

	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = graphicsDevice_->AllocateRtvHandle();

	// 2. SRVハンドルの確保 (既存のSrvManagerから空き枠を確保)
	// 再入場でも同時に存在するゲームシーンは1つなので、このSRV枠を再利用する。
	static const uint32_t srvIndex = SrvManager::GetInstance()->Allocate();
	D3D12_CPU_DESCRIPTOR_HANDLE srvCPU = SrvManager::GetInstance()->GetCPUDescriptorHandle(srvIndex);
	D3D12_GPU_DESCRIPTOR_HANDLE srvGPU = SrvManager::GetInstance()->GetGPUDescriptorHandle(srvIndex);

	// 3. RenderTexture のインスタンス化と初期化 (スライドの仕様：1280x720, ClearColorは赤)
	Vector4 clearColor{ 1.0f, 0.0f, 0.0f, 1.0f };
	renderTexture_ = std::make_unique<RenderTexture>();
	renderTexture_->Initialize(
		graphicsDevice_->GetDevice(),
		1280, 720,
		DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
		clearColor,
		rtvHandle, srvCPU, srvGPU
	);

	object3DManager_ = std::make_unique<Object3DManager>();
	object3DManager_->Initialize(graphicsDevice_);
	object3DManager_->SetDefaultCamera(camera_.get());

	skydome_ = std::make_unique<Skydome>();
	skydome_->Initialize(graphicsDevice_, camera_.get());
	InitializeScenery();

	player_ = std::make_unique<Player>();
	player_->Initialize(object3DManager_.get(), "player/player.obj");
	player_->SetScale({ 0.5f, 0.5f, 0.5f });
	player_->SetTranslate({ -1.0f, 0.0f, 0.0f });


	enemySpawnController_ = std::make_unique<EnemySpawnController>();
	enemySpawnController_->Initialize(object3DManager_.get(), "enemy/enemy.obj");
	enemySpawnController_->SetDespawnDistance(1000.0f);
	const float courseLength = railCamera_->GetPositionAtProgress(1.0f).z;
	constexpr float kEnemyDistance = 35.0f;
	for (int i = 0; i < MissionState::kTargetCount; ++i) {
		const int frame = i * 15 * 60;
		const float combatProgress = float(frame) * kRailSpeed + kEnemyDistance / courseLength;
		const Vector3 railPosition = railCamera_->GetPositionAtProgress(combatProgress);
		// Descend side by side inside the flight corridor.
		for (const float side : { -1.75f, 1.75f }) {
			const Vector3 destination{railPosition.x + side, railPosition.y, railPosition.z};
			const Vector3 entranceStart{destination.x, destination.y + 20.0f, destination.z};
			enemySpawnController_->AddSpawnEvent(frame, destination, entranceStart, 3 * 60);
		}
	}
	// スプライト共通部の初期化
	spriteManager_ = std::make_unique<SpriteManager>();
	spriteManager_->Initialize(graphicsDevice_);
	InitializeWind();

	TextureManager::GetInstance()->LoadTexture("Resources/uvChecker.png");
	TextureManager::GetInstance()->LoadTexture("Resources/monsterBall.png");
	TextureManager::GetInstance()->LoadTexture("Resources/circle2.png");
	TextureManager::GetInstance()->LoadTexture("Resources/white1x1.png");

	reticle3D_ = std::make_unique<Reticle3D>();
	reticle3D_->Initialize(
		spriteManager_.get(),
		winApp_);
	gameUi_ = std::make_unique<GameUi>();
	gameUi_->Initialize(spriteManager_.get());
	// タイトルに合わせた白文字画像。左上3、右上2、左下1、右下START。
	const char* startTexture = "Resources/UI/start-countdown.png";
	TextureManager::GetInstance()->LoadTexture(startTexture);
	startEffectSprite_ = std::make_unique<Sprite>();
	startEffectSprite_->Initialize(spriteManager_.get(), startTexture);
	startEffectSprite_->SetMonochromeMask(true);
	startEffectSprite_->SetAnchorPoint({0.5f, 0.5f});
	startEffectSprite_->SetPosition({640.0f, 360.0f});
	const char* startLabels = "Resources/UI/start-labels.png";
	TextureManager::GetInstance()->LoadTexture(startLabels);
	for (auto* sprite : { &startHeadingSprite_, &startObjectiveSprite_ }) {
		*sprite = std::make_unique<Sprite>();
		(*sprite)->Initialize(spriteManager_.get(), startLabels);
		(*sprite)->SetMonochromeMask(true);
		(*sprite)->SetAnchorPoint({0.5f, 0.5f});
	}
	const char* gameOverTexture = "Resources/UI/game-over-effect.png";
	TextureManager::GetInstance()->LoadTexture(gameOverTexture);
	for (auto* sprite : { &gameOverTitleSprite_, &gameOverReasonSprite_ }) {
		*sprite = std::make_unique<Sprite>();
		(*sprite)->Initialize(spriteManager_.get(), gameOverTexture);
		(*sprite)->SetMonochromeMask(true);
		(*sprite)->SetAnchorPoint({0.5f, 0.5f});
	}

	for (uint32_t i = 0; i < 5; ++i) {
		auto sprite = std::make_unique<Sprite>();
		sprite->Initialize(spriteManager_.get(), "Resources/uvChecker.png");
		if (i % 2 == 1)
		{
			sprite->ChangeTexture("Resources/monsterBall.png");
		}
		sprite->SetPosition({ 100.0f + i * 120.0f, 50.0f });
		sprite->SetSize({ 100.0f,100.0f });
		sprites_.push_back(std::move(sprite));
	}


	// --- 1. RootSignature の作成 ---
	D3D12_DESCRIPTOR_RANGE srvRange{};
	srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
	srvRange.NumDescriptors = 1;
	srvRange.BaseShaderRegister = 0; // t0
	srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

	D3D12_ROOT_PARAMETER rootParameters[1]{};
	rootParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
	rootParameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
	rootParameters[0].DescriptorTable.NumDescriptorRanges = 1;
	rootParameters[0].DescriptorTable.pDescriptorRanges = &srvRange;

	// サンプラーの設定 (s0)
	D3D12_STATIC_SAMPLER_DESC staticSampler{};
	staticSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
	staticSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	staticSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	staticSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	staticSampler.ShaderRegister = 0; // s0
	staticSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

	D3D12_ROOT_SIGNATURE_DESC rootSignatureDesc{};
	rootSignatureDesc.NumParameters = _countof(rootParameters);
	rootSignatureDesc.pParameters = rootParameters;
	rootSignatureDesc.NumStaticSamplers = 1;
	rootSignatureDesc.pStaticSamplers = &staticSampler;
	rootSignatureDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

	// ★修正: RootSignature のシリアライズと作成を有効化
	Microsoft::WRL::ComPtr<ID3DBlob> signatureBlob = nullptr;
	Microsoft::WRL::ComPtr<ID3DBlob> errorBlob = nullptr;
	HRESULT hr = D3D12SerializeRootSignature(&rootSignatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signatureBlob, &errorBlob);
	if (FAILED(hr)) {
		if (errorBlob) {
			OutputDebugStringA(reinterpret_cast<const char*>(errorBlob->GetBufferPointer()));
		}
		assert(false);
	}
	hr = graphicsDevice_->GetDevice()->CreateRootSignature(0, signatureBlob->GetBufferPointer(), signatureBlob->GetBufferSize(), IID_PPV_ARGS(&copyRootSignature_));
	assert(SUCCEEDED(hr));


	// --- 2. PipelineState (PSO) の作成 ---
	auto vertexShaderBlob = graphicsDevice_->CompileShader(L"Resources/shaders/Fullscreen.VS.hlsl", L"vs_6_0");
	auto pixelShaderBlob = graphicsDevice_->CompileShader(L"Resources/shaders/Vignette.PS.hlsl", L"ps_6_0");

	D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
	psoDesc.pRootSignature = copyRootSignature_.Get();
	psoDesc.VS = { vertexShaderBlob->GetBufferPointer(), vertexShaderBlob->GetBufferSize() };
	psoDesc.PS = { pixelShaderBlob->GetBufferPointer(), pixelShaderBlob->GetBufferSize() };

	// 頂点バッファを使わないため、InputLayout は空にする
	psoDesc.InputLayout = { nullptr, 0 };

	psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

	// 共通の設定（不透明描画または通常のブレンド）
	psoDesc.BlendState.RenderTarget[0].BlendEnable = FALSE;
	psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

	// カリングは行わない（三角形が画面より大きいため）
	psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;

	// 深度テストは行わない（ただの画面コピーのため）
	psoDesc.DepthStencilState.DepthEnable = FALSE;

	// 出力先（バックバッファ）のフォーマット（例: R8G8B8A8_UNORM）
	psoDesc.NumRenderTargets = 1;
	psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
	psoDesc.SampleDesc.Count = 1;

	// サンプルマスクを適切に設定する (0 のままだと何も描画されません)
	psoDesc.SampleMask = D3D12_DEFAULT_SAMPLE_MASK; // もしくは 0xFFFFFFFF

	// レンダーターゲットの設定
	psoDesc.NumRenderTargets = 1;

	// フォーマットをバックバッファに合わせて _SRGB に変更する
	psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;

	// コメントアウトを解除し、実際にPipelineStateオブジェクトを生成
	hr = graphicsDevice_->GetDevice()->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&copyPipelineState_));
	assert(SUCCEEDED(hr));
	StartMission();
	if (preview_ == Preview::GameOver) {
		// タイトルから墜落演出を確認する専用入口。通常の再挑戦には適用しない。
		startFrames_ = kCountdownFrames + kStartBannerFrames;
		while (mission_.GetHealth() > 0) {
			if (mission_.IsInvincible()) { mission_.Tick(); }
			else { mission_.Damage(); }
		}
		mission_.Resolve();
		crashStartPosition_ = player_->GetTranslate();
		crashStartRotation_ = player_->GetRotate();

	}
}

void GamePlayScene::Update() {

	input_->Update();
	++uiFrames_;
	player_->AdvancePropeller(1.0f / 60.0f);
	std::erase_if(projectileEffects_, [this](const ProjectileEffect& effect) {
		return uiFrames_ - effect.frame >= kProjectileEffectFrames;
	});
	if (input_->TriggerKey(DIK_F1)) { showDebug_ = !showDebug_; }
	if (input_->TriggerKey(DIK_ESCAPE)) {
		SceneManager::GetInstance()->ChangeScene("TITLE");
		return;
	}
	// 敵・弾・タイマーとカメラを止め、自機だけを墜落させる。
	if (mission_.GetPhase() == MissionState::Phase::GameOver) {
		++gameOverFrames_;
		UpdateCrashEffect();
		if (gameOverFrames_ >= kGameOverEffectFrames) {
			SceneManager::GetInstance()->ChangeScene(std::make_unique<GameOverScene>(mission_));
		}
		return;
	}
	if (mission_.GetPhase() == MissionState::Phase::Clear) {
		const int clearFrame = combatImpacts_.empty()
			? uiFrames_ + kDefeatMessageFrames
			: uiFrames_ - combatImpacts_.back().frame;
		if (clearFrame >= kClearEffectFrames) {
			SceneManager::GetInstance()->ChangeScene(std::make_unique<ClearScene>(mission_));
		} else if (clearFrame > kDefeatMessageFrames) {
			const float flightTime = float(clearFrame - kDefeatMessageFrames);
			const float speed = 0.035f + 0.002f * flightTime;
			Vector3 position = player_->GetTranslate();
			Vector3 rotation = player_->GetRotate();
			position.x += std::sin(rotation.y) * speed;
			position.z += std::cos(rotation.y) * speed;
			position.y += speed * 0.23f;
			rotation.x += (-0.18f - rotation.x) * 0.06f;
			rotation.z += (-0.38f - rotation.z) * 0.06f;
			player_->SetTranslate(position);
			player_->SetRotate(rotation);
			player_->UpdateTransform();
		}
		return;
	}
	// Start gameplay as soon as the START banner appears.
	if (startFrames_ < kCountdownFrames + kStartBannerFrames) {
		++startFrames_;
		if (startFrames_ < kCountdownFrames) { return; }
	}

	mission_.Tick();
	if (shotCooldown_ > 0) { --shotCooldown_; }
	if (showDebug_ && input_->TriggerKey(DIK_R)) {
		railCamera_->ToggleActive();
	}
	if (input_->TriggerKey(DIK_0)) {
		OutputDebugStringA("Hit 0\n");
	}


	// ゲーム処理

#ifdef USE_IMGUI
	if (showDebug_) {

		// Imguiのフレーム開始
	//ImGuiManager::GetInstance()->Begin();

	//ImGui::Begin("Sprites");

	ImGui::SliderInt("Selected", &selected_, 0, (int)sprites_.size() - 1);

	Sprite* s = sprites_[selected_].get();

	// sprite
	Vector2 pos = s->GetPosition();
	float   rot = s->GetRotation();
	Vector2 size = s->GetSize();
	Vector4 col = s->GetColor();

	if (ImGui::DragFloat2("Position", &pos.x, 1.0f)) s->SetPosition(pos);
	if (ImGui::DragFloat("Rotation", &rot, 0.01f))   s->SetRotation(rot);
	if (ImGui::DragFloat2("Size", &size.x, 1.0f))    s->SetSize(size);
	if (ImGui::ColorEdit4("Color", &col.x))          s->SetColor(col);

	// 3d object
	Vector3 playerPosition = player_->GetTranslate();
	Vector3 playerRotation = player_->GetRotate();

	if (ImGui::DragFloat3("Player Position", &playerPosition.x, 0.01f)) {
		player_->SetTranslate(playerPosition);
	}
	if (ImGui::DragFloat3("Player Rotation", &playerRotation.x, 0.01f)) {
		player_->SetRotate(playerRotation);
	}

	const Enemy* debugEnemy =
		enemySpawnController_->GetNearestEnemy(player_->GetTranslate());
	if (debugEnemy != nullptr) {
		Vector3 enemyPosition = debugEnemy->GetTranslate();
		Vector3 enemyRotation = debugEnemy->GetRotate();

		const bool positionChanged = ImGui::DragFloat3("Enemy Position", &enemyPosition.x, 0.01f);
		const bool rotationChanged = ImGui::DragFloat3("Enemy Rotation", &enemyRotation.x, 0.01f);
		if (positionChanged || rotationChanged) {
			enemySpawnController_->EditEnemyTransform(
				*debugEnemy,
				positionChanged ? std::optional{enemyPosition} : std::nullopt,
				rotationChanged ? std::optional{enemyRotation} : std::nullopt);
		}
	}

	// camera
	Vector3 cameraPos = camera_->GetTranslate();

	if (ImGui::DragFloat3("Camera Position", &cameraPos.x, 0.01f)) {
		camera_->SetTranslate(cameraPos);
	}

	Vector3 cameraRotate = camera_->GetRotate();

	if (ImGui::DragFloat3("Camera Rotation", &cameraRotate.x, 0.01f)) {
		camera_->SetRotate(cameraRotate);
	}

	// デモウィンドウの表示
	// ゲーム中のデモウィンドウは表示しない。

	//ImGuiManager::GetInstance()->End();
	}

#endif


	if (boostFrames_ > 0) { --boostFrames_; }
	if (boostFrames_ == 0 && (input_->TriggerKey(DIK_LSHIFT) || input_->TriggerKey(DIK_RSHIFT))) {
		boostFrames_ = kBoostFrames;
	}

	float rollMovement = 0.0f;
	if (rollFrames_ == 0) {
		rollDirection_ = float(input_->TriggerKey(DIK_E)) - float(input_->TriggerKey(DIK_Q));
		if (rollDirection_ != 0.0f) { rollFrames_ = kRollFrames; }
	}
	if (rollFrames_ > 0) {
		constexpr float kRollDistance = 1.6f;
		const float previousProgress = RollProgress(rollFrames_);
		const float progress = RollProgress(--rollFrames_);
		rollMovement = rollDirection_ * kRollDistance * (progress - previousProgress);
		rollAngle_ = rollFrames_ > 0 ? -rollDirection_ * 2.0f * std::numbers::pi_v<float> * progress : 0.0f;
	}

	player_->SetLocalRoll(rollAngle_);
	if (railCamera_->IsActive()) {
		constexpr float kRailMoveSpeed = 0.08f;
		const Vector2 previousOffset = railPlayerOffset_;
		if (input_->PushKey(DIK_A)) {
			railPlayerOffset_.x -= kRailMoveSpeed;
		}
		if (input_->PushKey(DIK_D)) {
			railPlayerOffset_.x += kRailMoveSpeed;
		}
		if (input_->PushKey(DIK_W)) {
			railPlayerOffset_.y += kRailMoveSpeed;
		}
		if (input_->PushKey(DIK_S)) {
			railPlayerOffset_.y -= kRailMoveSpeed;
		}

		railPlayerOffset_.x = std::clamp(railPlayerOffset_.x, -3.5f, 3.5f);
		railPlayerOffset_.y = std::clamp(railPlayerOffset_.y, -1.5f, 2.5f);
		const float horizontal = (railPlayerOffset_.x - previousOffset.x) / kRailMoveSpeed;
		railPlayerOffset_.x = std::clamp(railPlayerOffset_.x + rollMovement, -3.5f, 3.5f);

		railCamera_->SetSpeed(kRailSpeed * (boostFrames_ > 0 ? kBoostMultiplier : 1.0f));
		railCamera_->Update();
		const Vector3 railPosition = railCamera_->GetRailPosition();
		const Vector3 railRight = railCamera_->GetRight();
		const Vector3 playerPosition = {
			railPosition.x + railRight.x * railPlayerOffset_.x,
			railPosition.y + railPlayerOffset_.y,
			railPosition.z + railRight.z * railPlayerOffset_.x
		};
		player_->SetTranslate(playerPosition);
		player_->SetRotate(railCamera_->GetRailRotation());
		player_->UpdateMovementTilt(
			horizontal,
			(railPlayerOffset_.y - previousOffset.y) / kRailMoveSpeed);
		player_->UpdateTransform();
	}
	else {
		player_->Update(input_.get());
		Vector3 position = player_->GetTranslate();
		const Vector3& rotation = player_->GetRotate();
		position.x += std::cos(rotation.y) * rollMovement;
		position.z -= std::sin(rotation.y) * rollMovement;
		if (boostFrames_ > 0) {
			constexpr float kFreeBoostSpeed = 0.24f;
			position.x += std::sin(rotation.y) * kFreeBoostSpeed;
			position.z += std::cos(rotation.y) * kFreeBoostSpeed;
		}
		position.x = std::clamp(position.x, -12.0f, 12.0f);
		position.z = std::clamp(position.z, -4.0f, 30.0f);
		player_->SetTranslate(position);
		player_->UpdateTransform();
		UpdateFollowCamera();
	}

	enemySpawnController_->Update(player_->GetTranslate());
	skydome_->Update();
	reticle3D_->Update(*camera_);
	const auto removeMissingLockTargets = [this]() {
		std::erase_if(lockOnTargets_, [this](const Enemy* target) {
			return !enemySpawnController_->ContainsEnemy(target);
		});
		std::erase_if(lockAimFrames_, [this](const auto& entry) {
			return !enemySpawnController_->ContainsEnemy(entry.first);
		});
	};
	removeMissingLockTargets();

	const auto aimedTargets = reticle3D_->IsVisible()
		? enemySpawnController_->GetLockOnTargets(*camera_, reticle3D_->GetScreenPosition(), 65.0f)
		: std::vector<const Enemy*>{};
	std::erase_if(lockAimFrames_, [&aimedTargets](const auto& entry) {
		return std::find(aimedTargets.begin(), aimedTargets.end(), entry.first) == aimedTargets.end();
	});
	for (const Enemy* target : aimedTargets) {
		if (std::find(lockOnTargets_.begin(), lockOnTargets_.end(), target) != lockOnTargets_.end()) {
			continue;
		}
		if (++lockAimFrames_[target] >= kLockAimFrames) {
			lockOnTargets_.push_back(target);
			lockAimFrames_.erase(target);
		}
	}

	if (input_->PushKey(DIK_SPACE) && shotCooldown_ == 0) {
		SpawnPlayerBullet();
		shotCooldown_ = 12;
	}

	++enemyBulletTimer_;
	if (enemyBulletTimer_ >= 90) {
		enemyBulletTimer_ = 0;
		SpawnEnemyBullet();
	}

	UpdateProjectiles();
	CheckProjectileCollisions();

	removeMissingLockTargets();
	std::vector<Vector3> lockMarkerPositions;
	lockMarkerPositions.reserve(lockOnTargets_.size());
	for (const Enemy* target : lockOnTargets_) {
		lockMarkerPositions.push_back(target->GetTranslate());
	}
	reticle3D_->UpdateLockMarkers(*camera_, lockMarkerPositions);

	isPlayerEnemyColliding_ =
		enemySpawnController_->IsCollision(player_->GetCollider());

	if (isPlayerEnemyColliding_) { mission_.Damage(); }
	mission_.Resolve();
	if (rollFrames_ > 0 && mission_.GetPhase() != MissionState::Phase::Playing) {
		player_->SetLocalRoll(0.0f);
		player_->UpdateTransform();
	}
	if (mission_.GetPhase() == MissionState::Phase::GameOver) {
		gameOverFrames_ = 0;
		crashStartPosition_ = player_->GetTranslate();
		crashStartRotation_ = player_->GetRotate();
		player_->ResetMovementTilt();
		player_->UpdateTransform();
		return;
	}

#ifdef USE_IMGUI
	if (showDebug_) {
	ImGui::Text(
		"Camera: %s (R key)",
		railCamera_->IsActive() ? "CUBIC RAIL" : "THIRD PERSON"
	);
	ImGui::Text("Player Shot: SPACE");
	ImGui::Text("3D Reticle: Mouse Cursor");
	ImGui::Text(
		"Shot Type: %s",
		!lockOnTargets_.empty() ? "HOMING MISSILE" : "NORMAL BULLET"
	);
	ImGui::Text(
		"Enemies: %d",
		static_cast<int>(enemySpawnController_->GetEnemyCount())
	);
	ImGui::Text(
		"Enemy Spawn Frame: %d",
		enemySpawnController_->GetElapsedFrames()
	);
	ImGui::Text("Player Bullets: %d", static_cast<int>(playerBullets_.size()));
	ImGui::Text("Enemy Bullets: %d", static_cast<int>(enemyBullets_.size()));
	ImGui::Text(
		"Player vs Enemy: %s",
		isPlayerEnemyColliding_ ? "HIT" : "NONE"
	);
	}
#endif

	for (auto& sprite : sprites_) {
		//sprite->Update();
	}

}

void GamePlayScene::Draw() {
	auto cmdList = graphicsDevice_->GetCommandList();

	// 1. 状態を「レンダーターゲット」へ遷移
	renderTexture_->TransitionToRenderTarget(cmdList.Get());

	// 2. 描画先をレンダーテクスチャのRTVに切り替える
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = renderTexture_->GetRtvCPUHandle();
	D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = graphicsDevice_->GetDsvHandle();

	cmdList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

	// 3. レンダーテクスチャのクリア（スライド通り、設定した赤色等でクリアされる）
	float clearColor[4] = { 1.0f, 0.0f, 0.0f, 1.0f }; // 初期化時の色と合わせる
	cmdList->ClearRenderTargetView(rtvHandle, clearColor, 0, nullptr);
	cmdList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

	// 天球を最初に描画する
	SrvManager::GetInstance()->PreDraw();
	skydome_->Draw();

	// === 3Dオブジェクト描画 ===
	object3DManager_->SetCommonRenderState();
	for (auto& object : scenery_) {
		object->Update();
		object->Draw(skinCluster_);
	}
	if (mission_.GetPhase() != MissionState::Phase::Playing || !mission_.IsInvincible() || (uiFrames_ / 5) % 2 == 0) {
		player_->Draw(skinCluster_);
	}
	enemySpawnController_->Draw(skinCluster_);

	gameUi_->Begin();
	spriteManager_->SetCommonRenderState(true);
	DrawProjectileEffects();

#ifdef _DEBUG
	if (showDebug_) {

	Matrix4x4 viewProjectionMatrix = Multiply(
		camera_->GetViewMatrix(),
		camera_->GetProjectionMatrix()
	);

	const Vector4 playerColliderColor = isPlayerEnemyColliding_
		? Vector4{ 1.0f, 1.0f, 0.0f, 1.0f }
	: Vector4{ 0.0f, 1.0f, 0.0f, 1.0f };
	const Vector4 enemyColliderColor = isPlayerEnemyColliding_
		? Vector4{ 1.0f, 1.0f, 0.0f, 1.0f }
	: Vector4{ 1.0f, 0.0f, 0.0f, 1.0f };

	player_->GetCollider().Draw(
		viewProjectionMatrix,
		1280.0f,
		720.0f,
		playerColliderColor
	);
	for (std::size_t index = 0; index < enemySpawnController_->GetEnemyCount(); ++index) {
		const Enemy& enemy = enemySpawnController_->GetEnemyAt(index);
		enemy.GetCollider().Draw(
			viewProjectionMatrix,
			1280.0f,
			720.0f,
			enemyColliderColor
		);
	}

	for (const Projectile* bullet : playerBullets_) {
		bullet->GetCollider().Draw(
			viewProjectionMatrix,
			1280.0f,
			720.0f,
			{ 0.0f, 0.5f, 1.0f, 1.0f }
		);
	}
	for (const Projectile* bullet : enemyBullets_) {
		bullet->GetCollider().Draw(
			viewProjectionMatrix,
			1280.0f,
			720.0f,
			{ 1.0f, 0.2f, 0.1f, 1.0f }
		);
	}

	railCamera_->DrawDebug(
		viewProjectionMatrix,
		1280.0f,
		720.0f
	);
	Vector3 reticleDebugOrigin = player_->GetTranslate();
	// 機体の中心から照準への線を表示する。
	reticle3D_->DrawDebug(
		viewProjectionMatrix,
		reticleDebugOrigin,
		1280.0f,
		720.0f
	);

	}
#endif

	// 1. 描き込みが終わったので、状態を「シェーダーリソース（読み込み用）」へ遷移
	renderTexture_->TransitionToShaderResource(cmdList.Get());

	// 2. 描画先を「いつものバックバッファ」に戻す
	graphicsDevice_->SetBackBufferAsRenderTarget();

	cmdList->SetGraphicsRootSignature(copyRootSignature_.Get());
	cmdList->SetPipelineState(copyPipelineState_.Get());

	// プリミティブトポロジーを三角形に設定
	cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	// レンダーテクスチャの SRV（GPUハンドル）をシェーダーの register(t0) にバインド [cite: 2]
	D3D12_GPU_DESCRIPTOR_HANDLE srvGpuHandle = renderTexture_->GetSrvGPUHandle();
	cmdList->SetGraphicsRootDescriptorTable(0, srvGpuHandle);

	// 頂点3つで全画面に描画 
	cmdList->DrawInstanced(3, 1, 0, 0);

	// === スプライト描画 ===
	spriteManager_->SetCommonRenderState();
	if (boostFrames_ > 0 && mission_.GetPhase() == MissionState::Phase::Playing) {
		UpdateWind();
		for (const auto& streak : windStreaks_) {
			streak->Draw();
		}
	}
	DrawGameUi();
	DrawStartEffect();
	if (startFrames_ >= kCountdownFrames &&
		mission_.GetPhase() == MissionState::Phase::Playing) {
		const auto& viewProjection = camera_->GetViewProjectionMatrix();
		constexpr int kRingSegments = 32;
		constexpr float kRingRadius = 32.0f;
		for (const auto& [target, frames] : lockAimFrames_) {
			Vector2 center{};
			if (!ProjectToScreen(viewProjection, target->GetTranslate(), center)) {
				continue;
			}

			const auto ringPoint = [center](float fraction) {
				const float angle = (fraction * 2.0f - 0.5f) * std::numbers::pi_v<float>;
				return Vector2{
					center.x + std::cos(angle) * kRingRadius,
					center.y + std::sin(angle) * kRingRadius
				};
			};
			const float progress = static_cast<float>(frames) / kLockAimFrames;
			for (int segment = 0; segment < kRingSegments; ++segment) {
				const float from = static_cast<float>(segment) / kRingSegments;
				const float to = static_cast<float>(segment + 1) / kRingSegments;
				const Vector2 start = ringPoint(from);
				gameUi_->Line(start, ringPoint(to), 4.0f, {0.12f, 0.16f, 0.20f, 0.9f});
				if (from < progress) {
					gameUi_->Line(start, ringPoint((std::min)(to, progress)),
						3.0f, {1.0f, 0.65f, 0.18f, 1.0f});
				}
			}
		}
		reticle3D_->Draw(*gameUi_);
	}
	DrawGameOverEffect();
	DrawClearEffect();

}

void GamePlayScene::Finalize() {
	startHeadingSprite_.reset();
	startObjectiveSprite_.reset();
	gameOverTitleSprite_.reset();
	gameOverReasonSprite_.reset();
	startEffectSprite_.reset();
	gameUi_.reset();

	input_.reset();
	railCamera_.reset();
	camera_.reset();
	skydome_.reset();
	playerBullets_.clear();
	enemyBullets_.clear();
	projectilePool_.reset();
	reticle3D_.reset();
	player_.reset();
	enemySpawnController_.reset();
	scenery_.clear();
	sceneryColliders_.clear();
	object3DManager_.reset();

	sprites_.clear();

	for (auto& streak : windStreaks_) {
		streak.reset();
	}
	spriteManager_.reset();
}

GamePlayScene::GamePlayScene(Preview preview) : preview_(preview) {}

GamePlayScene::~GamePlayScene() {}

void GamePlayScene::StartMission()
{
	// このシーンに入場した時点で、新しいミッションを開始する。
	mission_.Start();
	startFrames_ = 0;
	gameOverFrames_ = 0;
	uiFrames_ = 0;
	boostFrames_ = 0;
	rollFrames_ = 0;
	rollDirection_ = 0.0f;
	rollAngle_ = 0.0f;
	player_->SetLocalRoll(0.0f);
	playerBullets_.clear();
	enemyBullets_.clear();
	projectilePool_->Reset();
	lockOnTargets_.clear();
	lockAimFrames_.clear();
	enemySpawnController_->Reset();
	enemyBulletTimer_ = 0;
	shotCooldown_ = 0;
	muzzleFlashFrame_ = -kMuzzleFlashFrames;
	combatImpacts_.clear();
	projectileEffects_.clear();
	isPlayerEnemyColliding_ = false;
	showDebug_ = false;
	railCamera_->Reset();
	railCamera_->SetSpeed(kRailSpeed);
	railCamera_->SetActive(true);
	railPlayerOffset_ = { 0.0f, 0.0f };
	player_->ResetMovementTilt();
	// 開始直後から、カメラと自機をレールの始点に揃える。
	railCamera_->Update();
	player_->SetTranslate(railCamera_->GetRailPosition());
	player_->SetRotate(railCamera_->GetRailRotation());
	player_->UpdateTransform();
	skydome_->Update();
	reticle3D_->Update(*camera_);
	reticle3D_->UpdateLockMarkers(*camera_, {});

}

void GamePlayScene::DrawGameUi()
{
	const Vector4 white{ 0.92f, 0.96f, 1.0f, 1.0f };
	const Vector4 muted{ 0.5f, 0.65f, 0.78f, 1.0f };
	const Vector4 orange{ 1.0f, 0.6f, 0.15f, 1.0f };
	const Vector4 cyan{ 0.2f, 0.9f, 0.9f, 1.0f };
	const Vector4 panel{ 0.025f, 0.045f, 0.08f, 0.94f };
	for (Projectile* bullet : playerBullets_) {
		bullet->Draw();
	}
	for (Projectile* bullet : enemyBullets_) {
		bullet->Draw();
	}
	const auto phase = mission_.GetPhase();
	if ((phase == MissionState::Phase::Playing || phase == MissionState::Phase::Clear) &&
		startFrames_ >= kCountdownFrames) {
		// 未ロックの敵にも目印を出し、空の背景に埋もれないようにする。
		const auto& vp = camera_->GetViewProjectionMatrix();
		for (std::size_t index = 0; index < enemySpawnController_->GetEnemyCount(); ++index) {
			const Enemy& enemy = enemySpawnController_->GetEnemyAt(index);
			Vector3 p = enemy.GetTranslate();
			p.y += 2.0f * enemy.GetScale().y;
			Vector2 screen{};
			if (!ProjectToScreen(vp, p, screen)) { continue; }
			const auto [x, y] = screen;
			if (x < 40.0f || x > 1240.0f || y < 128.0f || y > 650.0f) { continue; }
			if (std::find(lockOnTargets_.begin(), lockOnTargets_.end(), &enemy) != lockOnTargets_.end()) {
				continue;
			}
			gameUi_->Rect(x - 34.0f, y - 26.0f, 68.0f, 24.0f, panel);
			gameUi_->Text("ENEMY", x - 27.0f, y - 25.0f, 1.2f, orange);
		}
		DrawCombatFeedback();
		gameUi_->Rect(24, 20, 1232, 76, panel);
		gameUi_->Rect(24, 20, 4, 76, orange);
		gameUi_->Text("HP", 44, 42, 2, white);
		for (int i = 0; i < MissionState::kMaxHealth; ++i) {
			gameUi_->Rect(104.0f + float(i) * 38.0f, 46, 28, 22,
				i < mission_.GetHealth() ? cyan : Vector4{ 0.15f, 0.2f, 0.25f, 1.0f });
		}
		gameUi_->Text("TARGETS " + std::to_string(mission_.GetDefeated()) + "/5", 332, 42, 2, white);
		gameUi_->Text("TIME " + std::to_string(mission_.GetRemainingSeconds()), 668, 42, 2,
			mission_.GetRemainingSeconds() <= 15 ? orange : white);
		const bool hasLock = !lockOnTargets_.empty();
		gameUi_->Text(hasLock ? "LOCK ON" : "SEARCH",
			1040, 44, 1.5f, hasLock ? orange : muted);
		gameUi_->Rect(24, 666, 1232, 34, panel);
		gameUi_->Text("WASD MOVE   MOUSE AIM   HOLD SPACE FIRE   ESC TITLE   F1 DEBUG", 44, 671, 1.2f, white);
		if (mission_.IsInvincible()) {
			gameUi_->Rect(0, 0, 1280, 6, orange);
			gameUi_->Rect(0, 714, 1280, 6, orange);
		}
		return;
	}

}

void GamePlayScene::DrawProjectileEffects()
{
	const auto& vp = camera_->GetViewProjectionMatrix();
	for (const auto& effect : projectileEffects_) {
		const float progress = float(uiFrames_ - effect.frame) / kProjectileEffectFrames;
		const float opacity = 1.0f - progress;
		const bool enemy = effect.owner == ProjectileOwner::Enemy;
		const Vector4 color = enemy
			? Vector4{1.0f, 0.35f, 0.18f, opacity}
			: Vector4{0.25f, 0.82f, 1.0f, opacity};

		if (!effect.burst) {
			Vector2 screen{};
			float depth = 0.0f;
			if (!ProjectToScreen(vp, effect.position, screen, &depth)) { continue; }
			const float size = (enemy ? 6.0f : 5.0f) * opacity;
			gameUi_->Rect(screen.x - size * 0.5f, screen.y - size * 0.5f, size, size,
				{color.x, color.y, color.z, opacity * 0.65f}, depth);
			continue;
		}

		for (int i = 0; i < 8; ++i) {
			const float angle = float(i) * 0.7853982f + float(effect.frame % 8) * 0.2f;
			const Vector3 direction{std::cos(angle), std::sin(angle), (float(i % 3) - 1.0f) * 0.45f};
			const float distance = (0.8f + 0.25f * float(i % 3)) * progress;
			const Vector3 tail{
				effect.position.x + direction.x * distance,
				effect.position.y + direction.y * distance - 0.35f * progress * progress,
				effect.position.z + direction.z * distance
			};
			const Vector3 head{
				tail.x + direction.x * 0.25f * opacity,
				tail.y + direction.y * 0.25f * opacity,
				tail.z + direction.z * 0.25f * opacity
			};
			Vector2 start{}, end{};
			float startDepth = 0.0f, endDepth = 0.0f;
			if (ProjectToScreen(vp, tail, start, &startDepth) && ProjectToScreen(vp, head, end, &endDepth)) {
				gameUi_->Line(start, end, 1.0f + 2.0f * opacity, color, startDepth, endDepth);
			}
		}
	}
}

void GamePlayScene::DrawCombatFeedback()
{
	const auto& vp = camera_->GetViewProjectionMatrix();
	Vector2 center{};
	const int muzzleAge = uiFrames_ - muzzleFlashFrame_;
	if (muzzleAge < kMuzzleFlashFrames && ProjectToScreen(vp, muzzleFlashPosition_, center)) {
		const float opacity = 1.0f - float(muzzleAge) / kMuzzleFlashFrames;
		const Vector4 glow{0.3f, 0.85f, 1.0f, opacity};
		const float radius = 7.0f + 10.0f * opacity;
		gameUi_->Line({center.x - radius, center.y}, {center.x + radius, center.y}, 3.0f, glow);
		gameUi_->Line({center.x, center.y - radius}, {center.x, center.y + radius}, 3.0f, glow);
		gameUi_->Rect(center.x - 3.0f, center.y - 3.0f, 6.0f, 6.0f, {1.0f, 1.0f, 1.0f, opacity});
	}

	for (const auto& impact : combatImpacts_) {
		const int age = uiFrames_ - impact.frame;
		if (age >= kImpactFrames) { continue; }

		if (age < 7 && ProjectToScreen(vp, impact.position, center)) {
			const float flash = 1.0f - float(age) / 7.0f;
			gameUi_->Rect(center.x - 5.0f, center.y - 5.0f, 10.0f, 10.0f, {1.0f, 0.95f, 0.65f, flash});
		}

		constexpr int kSparkCount = 18;
		constexpr float kGoldenAngle = 2.3999632f;
		constexpr float kGravity = 14.0f;
		for (int i = 0; i < kSparkCount; ++i) {
			const int lifetime = kImpactFrames - 2 * (i % 5);
			if (age >= lifetime) { continue; }

			const float angle = kGoldenAngle * float(i) + 0.15f * float(impact.frame % 24);
			const float vertical = 1.0f - 2.0f * (float(i) + 0.5f) / float(kSparkCount);
			const float horizontal = std::sqrt(1.0f - vertical * vertical);
			const float speed = 6.0f + 1.5f * float(i % 6);
			const Vector3 velocity{
				speed * horizontal * std::cos(angle),
				speed * vertical + 2.0f,
				speed * horizontal * std::sin(angle)
			};
			const auto sparkPosition = [&](float time) {
				return Vector3{
					impact.position.x + velocity.x * time,
					impact.position.y + velocity.y * time - 0.5f * kGravity * time * time,
					impact.position.z + velocity.z * time
				};
			};

			const float tailTime = float(age) / 60.0f;
			const float headTime = tailTime + 2.0f / 60.0f;
			Vector2 tail{}, head{};
			if (!ProjectToScreen(vp, sparkPosition(tailTime), tail) ||
				!ProjectToScreen(vp, sparkPosition(headTime), head)) { continue; }

			const float opacity = 1.0f - float(age) / float(lifetime);
			gameUi_->Line(tail, head, 1.0f + 2.5f * opacity,
				{1.0f, 0.27f + 0.65f * opacity, 0.08f + 0.42f * opacity, opacity});
		}
	}


	if (!combatImpacts_.empty()) {
		const int age = uiFrames_ - combatImpacts_.back().frame;
		if (age < kDefeatMessageFrames) {
			const float opacity = std::clamp(float(kDefeatMessageFrames - age) / 12.0f, 0.0f, 1.0f);
			gameUi_->Rect(529.0f, 108.0f, 222.0f, 32.0f, {0.025f, 0.045f, 0.08f, 0.85f * opacity});
			gameUi_->CenteredText("TARGET DOWN", 109.0f, 1.6f, {1.0f, 0.7f, 0.25f, opacity});
		}
	}
}

void GamePlayScene::DrawStartEffect()
{
	if (startFrames_ >= kCountdownFrames + kStartBannerFrames) { return; }
	// DrawGameUiと同じ描画プールを使うため、ここではBeginを呼ばない。
	const bool counting = startFrames_ < kCountdownFrames;
	const float release = counting ? 0.0f : std::clamp(
		float(startFrames_ - kCountdownFrames) / float(kStartBannerFrames), 0.0f, 1.0f);
	const float alpha = 1.0f - release;
	const float beat = float(startFrames_ % 60) / 60.0f;
	const float pop = counting ? 1.0f + 0.45f * (1.0f - beat) * (1.0f - beat) : 1.0f + release * 0.3f;
	const Vector4 cyan{0.2f, 0.9f, 0.9f, alpha};
	gameUi_->Rect(0, 0, 1280, 720, {0.01f, 0.025f, 0.06f, 0.28f * alpha});
	const auto& labels = TextureManager::GetInstance()->GetMetaData("Resources/UI/start-labels.png");
	const float labelWidth = float(labels.width);
	const float labelHeight = float(labels.height);
	startHeadingSprite_->SetTextureLeftTop({0.0f, labelHeight * (counting ? 0.1f : 0.3875f)});
	startHeadingSprite_->SetTextureSize({labelWidth, labelHeight * 0.2f});
	startHeadingSprite_->SetPosition({640.0f, 244.0f});
	startHeadingSprite_->SetSize({counting ? 480.0f : 360.0f, counting ? 96.0f : 72.0f});
	startHeadingSprite_->SetColor({1.0f, 1.0f, 1.0f, alpha});
	startHeadingSprite_->Update();
	startHeadingSprite_->Draw();
	const int cell = counting ? startFrames_ / 60 : 3;
	const auto& metadata = TextureManager::GetInstance()->GetMetaData("Resources/UI/start-countdown.png");
	const Vector2 cellSize{float(metadata.width) * 0.5f, float(metadata.height) * 0.5f};
	startEffectSprite_->SetTextureLeftTop({float(cell % 2) * cellSize.x, float(cell / 2) * cellSize.y});
	startEffectSprite_->SetTextureSize(cellSize);
	const float imageSize = (counting ? 320.0f : 512.0f) * pop;
	startEffectSprite_->SetSize({imageSize, imageSize});
	startEffectSprite_->SetColor({1.0f, 1.0f, 1.0f, alpha});
	startEffectSprite_->Update();
	startEffectSprite_->Draw();
	startObjectiveSprite_->SetTextureLeftTop({0.0f, labelHeight * 0.6875f});
	startObjectiveSprite_->SetTextureSize({labelWidth, labelHeight * 0.2f});
	startObjectiveSprite_->SetPosition({640.0f, 474.0f});
	startObjectiveSprite_->SetSize({420.0f, 84.0f});
	startObjectiveSprite_->SetColor({1.0f, 1.0f, 1.0f, alpha});
	startObjectiveSprite_->Update();
	startObjectiveSprite_->Draw();
	// 1秒ごとに点灯する準備ランプ。
	for (int i = 0; i < 3; ++i) {
		const bool lit = !counting || startFrames_ / 60 >= i;
		gameUi_->Rect(568.0f + float(i) * 52.0f, 514, 40, 5,
			lit ? cyan : Vector4{0.15f, 0.2f, 0.25f, alpha});
	}
}

void GamePlayScene::UpdateCrashEffect()
{
	// 最初の衝撃の後、失速して機首を下げながら重力で加速する。
	// カメラは追従させず、機体が画面下に消えるまで見送る。
	const float frame = float(gameOverFrames_);
	const float fall = std::clamp(frame - 10.0f, 0.0f, float(kGameOverEffectFrames));
	const float tilt = std::clamp(fall / 75.0f, 0.0f, 1.0f);
	const float eased = tilt * tilt * (3.0f - 2.0f * tilt);
	const float forward = 0.025f * fall;
	const float sideways = 0.008f * fall;
	const float yaw = crashStartRotation_.y;
	player_->SetTranslate({
		crashStartPosition_.x + std::sin(yaw) * forward + std::cos(yaw) * sideways,
		crashStartPosition_.y - 0.0008f * fall * fall,
		crashStartPosition_.z + std::cos(yaw) * forward - std::sin(yaw) * sideways
	});
	player_->SetRotate({
		crashStartRotation_.x + 0.95f * eased,
		crashStartRotation_.y + 0.2f * eased,
		crashStartRotation_.z - 1.35f * eased + std::sin(frame * 0.25f) * 0.06f * (1.0f - tilt)
	});
	player_->UpdateTransform();
}

void GamePlayScene::DrawClearEffect()
{
	if (mission_.GetPhase() != MissionState::Phase::Clear) { return; }
	const float frame = float(uiFrames_ - (combatImpacts_.empty() ? 0 : combatImpacts_.back().frame + kDefeatMessageFrames));
	if (frame <= 0.0f) { return; }

	const float reveal = std::clamp(frame / 22.0f, 0.0f, 1.0f);
	const float width = 720.0f * (1.0f - (1.0f - reveal) * (1.0f - reveal));
	const float textAlpha = std::clamp((frame - 8.0f) / 18.0f, 0.0f, 1.0f);
	const float fade = std::clamp((frame - 57.0f) / 32.0f, 0.0f, 1.0f);
	const Vector4 green{0.35f, 1.0f, 0.68f, reveal};

	gameUi_->Rect(0, 0, 1280, 720, {0.01f, 0.045f, 0.035f, reveal * 0.28f});

	// Keep the streaks near the edges so the ship and banner stay readable.
	constexpr int kStreakCount = 16;
	constexpr float kFullTurn = 6.2831853f;
	const float boost = std::clamp((frame - 8.0f) / 44.0f, 0.0f, 1.0f);
	const float travel = frame * (0.012f + 0.00022f * frame);
	for (int i = 0; i < kStreakCount; ++i) {
		const float angle = (float(i) + 0.5f) * kFullTurn / float(kStreakCount);
		const float phase = std::fmod(travel + float(i) * 0.37f, 1.0f);
		const float radius = 0.57f + phase * 0.53f;
		const float length = 0.045f + boost * 0.12f;
		const Vector2 direction{640.0f * std::cos(angle), 360.0f * std::sin(angle)};
		const Vector2 start{640.0f + direction.x * radius, 360.0f + direction.y * radius};
		const Vector2 end{start.x + direction.x * length, start.y + direction.y * length};
		const float opacity = std::sin(phase * 3.1415927f) * boost * 0.65f;
		gameUi_->Line(start, end, 1.5f + boost, {0.54f, 1.0f, 0.83f, opacity});
	}

	gameUi_->Rect(640 - width * 0.5f, 150, width, 88, {0.01f, 0.065f, 0.055f, reveal * 0.9f});
	gameUi_->Rect(640 - width * 0.5f, 150, width, 2, green);
	gameUi_->Rect(640 - width * 0.5f, 236, width, 2, green);
	gameUi_->CenteredText("MISSION CLEAR", 194.0f - textAlpha * 26.0f, 3.0f,
		{0.76f, 1.0f, 0.87f, textAlpha});
	if (fade > 0.0f) {
		gameUi_->Rect(0, 0, 1280, 720, {0, 0, 0, fade});
	}
}

void GamePlayScene::DrawGameOverEffect()
{
	if (mission_.GetPhase() != MissionState::Phase::GameOver) { return; }
	// DrawGameUiが開始したプールを継続して使う。
	const float frame = float(gameOverFrames_);
	const float flash = std::clamp(1.0f - frame / 18.0f, 0.0f, 1.0f);
	const float dark = std::clamp((frame - 70.0f) / 65.0f, 0.0f, 1.0f);
	gameUi_->Rect(0, 0, 1280, 720, {0.9f, 0.06f, 0.025f, flash * 0.65f});
	gameUi_->Rect(0, 0, 1280, 720, {0.015f, 0.005f, 0.02f, dark * 0.85f});
	const float shutter = std::clamp(frame / 40.0f, 0.0f, 1.0f) * 112.0f;
	gameUi_->Rect(0, 0, 1280, shutter, {0, 0, 0, 1});
	gameUi_->Rect(0, 720 - shutter, 1280, shutter, {0, 0, 0, 1});
	const float alpha = std::clamp((frame - 75.0f) / 25.0f, 0.0f, 1.0f);
	const float pop = 1.0f + 0.27f * (1.0f - alpha);
	const float lineWidth = 520.0f * alpha;
	gameUi_->Rect(640 - lineWidth * 0.5f, 310, lineWidth, 2, {1.0f, 0.2f, 0.12f, alpha});
	// 生成画像の各行を切り出す。黒背景は開始演出と同じマスクで透過する。
	const auto& metadata = TextureManager::GetInstance()->GetMetaData("Resources/UI/game-over-effect.png");
	const float textureWidth = float(metadata.width);
	const float textureHeight = float(metadata.height);
	gameOverTitleSprite_->SetTextureLeftTop({0.0f, textureHeight * 0.1f});
	gameOverTitleSprite_->SetTextureSize({textureWidth, textureHeight * 0.2f});
	gameOverTitleSprite_->SetPosition({640.0f, 367.0f});
	gameOverTitleSprite_->SetSize({680.0f * pop, 136.0f * pop});
	gameOverTitleSprite_->SetColor({1.0f, 1.0f, 1.0f, alpha});
	gameOverTitleSprite_->Update();
	gameOverTitleSprite_->Draw();
	const bool signalLost = mission_.GetHealth() == 0;
	gameOverReasonSprite_->SetTextureLeftTop({0.0f, textureHeight * (signalLost ? 0.425f : 0.7f)});
	gameOverReasonSprite_->SetTextureSize({textureWidth, textureHeight * 0.2f});
	gameOverReasonSprite_->SetPosition({640.0f, 429.0f});
	gameOverReasonSprite_->SetSize({signalLost ? 340.0f : 460.0f, signalLost ? 68.0f : 92.0f});
	gameOverReasonSprite_->SetColor({0.92f, 0.96f, 1.0f, alpha});
	gameOverReasonSprite_->Update();
	gameOverReasonSprite_->Draw();
}

void GamePlayScene::InitializeScenery()
{
	constexpr char kGroundModel[] = "city/ground.obj";
	constexpr char kBuildingModel[] = "city/building.obj";
	ModelManager::GetInstance()->LoadModel(kGroundModel);
	ModelManager::GetInstance()->LoadModel(kBuildingModel);

	auto addScenery = [this](const char* model, const Vector3& position, const Vector3& scale) {
		auto object = std::make_unique<Object3D>();
		object->Initialize(object3DManager_.get());
		object->SetModel(model);
		object->SetTranslate(position);
		object->SetScale(scale);
		scenery_.push_back(std::move(object));
	};

	auto addCollider = [this](const Vector3& center, const Vector3& halfSize) {
		auto& collider = sceneryColliders_.emplace_back();
		collider.SetCenter(center);
		collider.SetHalfSize(halfSize);
		collider.SetAttribute(CollisionLayer::Scenery);
		collider.SetMask(CollisionLayer::PlayerBullet | CollisionLayer::EnemyBullet);
	};
	auto addBuilding = [&](const Vector3& position, const Vector3& scale) {
		addScenery(kBuildingModel, position, scale);
		// The main block and the narrower rooftop structure in building.obj.
		addCollider({position.x, position.y + scale.y * 0.5f, position.z},
			{scale.x * 0.5f, scale.y * 0.5f, scale.z * 0.5f});
		addCollider({position.x, position.y + scale.y * 1.085f, position.z},
			{scale.x * 0.3f, scale.y * 0.085f, scale.z * 0.3f});
	};

	const float courseLength = railCamera_->GetPositionAtProgress(1.0f).z;
	const float halfCourseLength = courseLength * 0.5f;
	constexpr float kGroundHeight = -6.0f;
	const Vector3 groundPosition{0.0f, kGroundHeight, halfCourseLength + 9.0f};
	const Vector3 groundScale{90.0f, 1.0f, halfCourseLength + 51.0f};
	addScenery(kGroundModel, groundPosition, groundScale);
	addCollider(groundPosition, {groundScale.x, 0.0f, groundScale.z});

	// Keep roadside buildings visible past the end of the rail.
	constexpr float kBlockSpacing = 13.0f;
	const int blockCount = static_cast<int>((courseLength + 40.0f) / kBlockSpacing);
	for (int block = 0; block < blockCount; ++block) {
		const float distance = 4.0f + kBlockSpacing * float(block);
		const float progress = distance / courseLength;
		const Vector3 railPosition = railCamera_->GetPositionAtProgress(progress);
		for (int side : {-1, 1}) {
			const int variation = block + (side > 0 ? 3 : 0);
			const float setback = 7.5f + 0.75f * float((variation * 3) % 5);
			const float height = 4.0f + float((variation * 7) % 5);
			const float width = 3.0f + float(variation % 3);
			const float z = distance + (side > 0 ? 5.0f : 0.0f);
			addBuilding({railPosition.x + float(side) * setback, kGroundHeight, z},
				{width, height, 5.0f + float(variation % 4)});

			const float outerHeight = 9.0f + float((variation * 5) % 8);
			addBuilding({railPosition.x + float(side) * (23.0f + float((variation * 3) % 9)), kGroundHeight, z + 3.0f},
				{7.0f + float(variation % 3), outerHeight, 8.0f});
		}
	}
}

void GamePlayScene::InitializeWind()
{
	constexpr char kWindTexture[] = "Resources/city/wind.png";
	TextureManager::GetInstance()->LoadTexture(kWindTexture);
	for (auto& streak : windStreaks_) {
		streak = std::make_unique<Sprite>();
		streak->Initialize(spriteManager_.get(), kWindTexture);
		streak->SetTextureSize({128.0f, 16.0f});
		streak->SetAnchorPoint({0.5f, 0.5f});
	}
}

void GamePlayScene::UpdateWind()
{
	const Matrix4x4 world = player_->GetWorldMatrix();
	const Matrix4x4 worldViewProjection = Multiply(world, camera_->GetViewProjectionMatrix());
	const float elapsed = float(kBoostFrames - boostFrames_);
	const float fade = std::clamp(float(boostFrames_) / 8.0f, 0.0f, 1.0f);

	for (size_t i = 0; i < windStreaks_.size(); ++i) {
		const float side = i % 2 == 0 ? -1.0f : 1.0f;
		const float lane = float(i / 2);
		const float phase = std::fmod(elapsed / 10.0f + lane / 3.0f, 1.0f);
		const Vector3 wing = {side * (2.75f - 0.18f * lane), 0.16f, 1.3f - 0.2f * lane};
		const Vector3 tail = {wing.x + side * 0.28f, wing.y, wing.z - (2.2f + phase * 1.4f)};
		Vector2 start{};
		Vector2 end{};
		auto& streak = windStreaks_[i];
		if (!ProjectToScreen(worldViewProjection, wing, start) ||
			!ProjectToScreen(worldViewProjection, tail, end)) {
			streak->SetColor({0.8f, 0.93f, 1.0f, 0.0f});
			streak->Update();
			continue;
		}
		const Vector2 direction = {end.x - start.x, end.y - start.y};
		streak->SetPosition({(start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f});
		streak->SetRotation(std::atan2(direction.y, direction.x));
		streak->SetSize({std::hypot(direction.x, direction.y), 3.5f});
		streak->SetColor({0.8f, 0.93f, 1.0f, fade * (0.4f + 0.5f * std::sin(phase * std::numbers::pi_v<float>))});
		streak->Update();
	}
}

void GamePlayScene::UpdateFollowCamera()
{
	const Vector3 playerPosition = player_->GetTranslate();
	const float playerYaw = player_->GetRotate().y;
	constexpr float kFollowDistance = 9.0f;
	constexpr float kFollowHeight = 4.0f;
	constexpr float kPitch = 0.35f;
	constexpr float kFollowRate = 0.12f;

	const Vector3 desiredCameraPosition = {
		playerPosition.x - std::sin(playerYaw) * kFollowDistance,
		playerPosition.y + kFollowHeight,
		playerPosition.z - std::cos(playerYaw) * kFollowDistance
	};
	const Vector3 cameraPosition = Lerp(
		camera_->GetTranslate(),
		desiredCameraPosition,
		kFollowRate
	);

	camera_->SetTranslate(cameraPosition);
	camera_->SetRotate({ kPitch, playerYaw, 0.0f });
	camera_->Update();
}

void GamePlayScene::SpawnPlayerBullet()
{
	Vector3 start = player_->GetTranslate();
	// 機体中心から発射する。

	const Vector3 target = reticle3D_->GetWorldPosition();
	const Vector3 directionVector = {
		target.x - start.x,
		target.y - start.y,
		target.z - start.z
	};
	const Vector3 direction = Normalize(directionVector);
	start.x += direction.x * 0.8f;
	start.y += direction.y * 0.8f;
	start.z += direction.z * 0.8f;
	muzzleFlashPosition_ = start;
	muzzleFlashFrame_ = uiFrames_;

	for (const Enemy* lockedTarget : lockOnTargets_) {
		const Vector3 position = lockedTarget->GetTranslate();
		const Vector3 launchDirection = Normalize(Vector3{
			position.x - start.x,
			position.y - start.y,
			position.z - start.z
		});
		HomingProjectile* bullet = projectilePool_->Acquire<HomingProjectile>(
			[this, lockedTarget, start, launchDirection](HomingProjectile& projectile) {
				projectile.Initialize(
					spriteManager_.get(),
					enemySpawnController_.get(),
					lockedTarget,
					start,
					{
						launchDirection.x * 0.13f,
						launchDirection.y * 0.13f,
						launchDirection.z * 0.13f
					}
				);
			}
		);
		playerBullets_.push_back(bullet);
	}
	if (!lockOnTargets_.empty()) {
		return;
	}

	NormalProjectile* bullet = projectilePool_->Acquire<NormalProjectile>(
		[this, start, direction](NormalProjectile& projectile) {
			projectile.Initialize(
				spriteManager_.get(),
				start,
				{
					direction.x * 0.15f,
					direction.y * 0.15f,
					direction.z * 0.15f
				}
			);
		}
	);
	playerBullets_.push_back(bullet);
}

void GamePlayScene::SpawnEnemyBullet()
{
	const Enemy* shootingEnemy =
		enemySpawnController_->GetNearestEnemy(player_->GetTranslate());
	if (shootingEnemy == nullptr || shootingEnemy->IsEntering()) {
		return;
	}

	Vector3 start = shootingEnemy->GetTranslate();
	// 敵機の中心から発射する。

	Vector3 target = player_->GetTranslate();
	// 自機の中心を狙う。

	const Vector3 directionVector = {
		target.x - start.x,
		target.y - start.y,
		target.z - start.z
	};
	const Vector3 direction = Normalize(directionVector);
	start.x += direction.x * 0.8f;
	start.y += direction.y * 0.8f;
	start.z += direction.z * 0.8f;

	Projectile* bullet = projectilePool_->Acquire<Projectile>(
		[this, start, direction](Projectile& projectile) {
			projectile.Initialize(
				spriteManager_.get(),
				"Resources/circle2.png",
				ProjectileOwner::Enemy,
				start,
				{
					direction.x * 0.07f,
					direction.y * 0.07f,
					direction.z * 0.07f
				},
				{ 1.0f, 0.2f, 0.1f, 1.0f }
			);
		}
	);
	enemyBullets_.push_back(bullet);
}

void GamePlayScene::UpdateProjectiles()
{
	auto updateBullets = [this](auto& bullets) {
		for (auto& bullet : bullets) {
			bullet->Update(*camera_);
			if (bullet->IsActive() && std::any_of(sceneryColliders_.begin(), sceneryColliders_.end(),
				[&bullet](const Collider& scenery) { return bullet->GetCollider().IsCollision(scenery); })) {
				projectileEffects_.push_back({bullet->GetPosition(), uiFrames_, bullet->GetOwner(), true});
				bullet->Deactivate();
			} else if (bullet->IsActive() && uiFrames_ % 4 == 0) {
				projectileEffects_.push_back({bullet->GetPosition(), uiFrames_, bullet->GetOwner(), false});
			}
		}
	};
	updateBullets(playerBullets_);
	updateBullets(enemyBullets_);
}

void GamePlayScene::CheckProjectileCollisions()
{
	for (auto& playerBullet : playerBullets_) {
		if (!playerBullet->IsActive()) {
			continue;
		}

		if (enemySpawnController_->HitEnemy(playerBullet->GetCollider())) {
			combatImpacts_.push_back({playerBullet->GetPosition(), uiFrames_});
			mission_.DefeatEnemy();
			playerBullet->Deactivate();
			continue;
		}

		for (auto& enemyBullet : enemyBullets_) {
			if (!enemyBullet->IsActive()) {
				continue;
			}

			if (playerBullet->GetCollider().IsCollision(enemyBullet->GetCollider())) {
				projectileEffects_.push_back({playerBullet->GetPosition(), uiFrames_, ProjectileOwner::Player, true});
				playerBullet->Deactivate();
				enemyBullet->Deactivate();
				break;
			}
		}
	}

	for (auto& enemyBullet : enemyBullets_) {
		if (enemyBullet->IsActive() &&
			enemyBullet->GetCollider().IsCollision(player_->GetCollider())) {
			projectileEffects_.push_back({enemyBullet->GetPosition(), uiFrames_, ProjectileOwner::Enemy, true});
			enemyBullet->Deactivate();
			mission_.Damage();
		}
	}

	auto removeInactive = [](const Projectile* bullet) {
		return !bullet->IsActive();
	};

	playerBullets_.erase(
		std::remove_if(playerBullets_.begin(), playerBullets_.end(), removeInactive),
		playerBullets_.end()
	);
	enemyBullets_.erase(
		std::remove_if(enemyBullets_.begin(), enemyBullets_.end(), removeInactive),
		enemyBullets_.end()
	);
}
