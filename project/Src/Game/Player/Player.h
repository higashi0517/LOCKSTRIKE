#pragma once

#include "Object3D.h"
#include "Collider.h"
#include <memory>
#include <string>

class Object3DManager;
class Input;
struct SkinCluster;

class Player
{
public:
	void Initialize(Object3DManager* object3DManager, const std::string& modelFileName);
	void Update(Input* input);
	void UpdateMovementTilt(float horizontal, float vertical);
	void ResetMovementTilt();
	void UpdateTransform();
	void AdvancePropeller(float deltaTime);
	void Draw(const SkinCluster& skinCluster);

	void SetTranslate(const Vector3& translate);
	void SetRotate(const Vector3& rotate);
	void SetLocalRoll(float angle) { localRoll_ = angle; }
	Matrix4x4 GetWorldMatrix() const;
	void SetScale(const Vector3& scale);

	const Vector3& GetTranslate() const;
	const Vector3& GetRotate() const;
	const Vector3& GetScale() const;
	const Collider& GetCollider() const { return collider_; }

private:
	std::unique_ptr<Object3D> object3D_;
	std::unique_ptr<Object3D> propeller_;
	float propellerAngle_ = 0.0f;
	Collider collider_;
	Vector3 baseRotation_{};
	Vector3 movementTilt_{};
	float localRoll_ = 0.0f;
	void ApplyRotation();
	void UpdateCollider();
};
