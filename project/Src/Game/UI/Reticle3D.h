#pragma once

#include "Camera.h"
#include "Sprite.h"
#include <memory>
#include <array>
#include <span>
#include <vector>

class GameUi;
class SpriteManager;
class WinApp;

// カメラ前方の3D座標を画面へ投影して表示する照準
class Reticle3D
{
public:
	void Initialize(SpriteManager* spriteManager, WinApp* winApp);
	void Update(const Camera& camera);
	void Draw(GameUi& ui);
	void UpdateLockMarkers(const Camera& camera, std::span<const Vector3> targetPositions);
	void DrawDebug(
		const Matrix4x4& viewProjectionMatrix,
		const Vector3& playerPosition,
		float screenWidth,
		float screenHeight) const;

	const Vector3& GetWorldPosition() const { return worldPosition_; }
	const Vector2& GetScreenPosition() const { return screenPosition_; }
	bool IsVisible() const { return isVisible_; }
	bool IsLocked() const { return isLocked_; }

private:
	bool WorldToScreen(
		const Camera& camera,
		const Vector3& worldPosition,
		Vector2& screenPosition) const;
	struct LockMarker {
		std::array<std::unique_ptr<Sprite>, 8> corners;
		std::array<std::unique_ptr<Sprite>, 8> outlines;
		std::array<std::unique_ptr<Sprite>, 7> label;
		std::unique_ptr<Sprite> background;
		Vector2 labelCenter{};
	};

	LockMarker CreateLockMarker() const;
	void UpdateLockMarker(LockMarker& marker, const Vector2& center, float pulse, const Vector2& labelCenter);

	SpriteManager* spriteManager_ = nullptr;
	std::vector<LockMarker> lockMarkers_;
	std::size_t visibleLockMarkers_ = 0;
	float lockPulse_ = 0.0f;

	WinApp* winApp_ = nullptr;
	Vector3 worldPosition_ = { 0.0f, 0.0f, 0.0f };
	Vector2 screenPosition_ = { 640.0f, 360.0f };
	float distance_ = 20.0f;
	bool isVisible_ = false;
	bool isLocked_ = false;
};
