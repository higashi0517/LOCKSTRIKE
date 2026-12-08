#pragma once
#include "Sprite.h"
#include <string>
#include <vector>
#include <d3d12.h>
#include "Model.h"
#include "Camera.h"
#include "Animation.h"

struct SkinCluster;

class Object3DManager;
class Object3D
{
private:
	Object3DManager* object3DManager = nullptr;

	struct TransformationMatrix {
		Matrix4x4 WVP;
		Matrix4x4 World;
	};

	struct DirectionalLight {
		Vector4 color;
		Vector3 direction;
		float intensity;
	};

	// WVP行列バッファリソース
	Microsoft::WRL::ComPtr<ID3D12Resource> wvpResource;
	// WVP行列データを指すポインタ
	TransformationMatrix* transformationMatrixData = nullptr;

	// 平行光源バッファリソース
	Microsoft::WRL::ComPtr<ID3D12Resource> directionalLightResource;
	// 平行光源データを指すポインタ
	DirectionalLight* directionalLightData = nullptr;

	static constexpr EulerTransform kDefaultTransform{
		.scale = {1.0f, 1.0f, 1.0f},
		.rotate = {0.0f, 0.0f, 0.0f},
		.translate = {0.0f, 0.0f, 0.0f}
	};
	EulerTransform transform = kDefaultTransform;
	//Transform cameraTransform;

	Model* model = nullptr;

	// カメラ
	Camera* camera = nullptr;

	Animation* animation_ = nullptr;
	float animationTime_ = 0.0f;

public:
	// 初期化
	void Initialize(Object3DManager* object3DManager);
	// 更新
	void Update();
	void Update(const Matrix4x4& worldMatrix);
	// 描画
	void Draw(const SkinCluster& skinCluster);

	// setter
	void SetModel(const std::string& filePath);
	//void SetModel(Model* model_) { this->model = model_; }
	void SetTranslate(const Vector3& translate_) { this->transform.translate = translate_; }
	void SetScale(const Vector3& scale_) { this->transform.scale = scale_; }
	void SetRotate(const Vector3& rotate_) { this->transform.rotate = rotate_; }
	void SetCamera(Camera* camera_) { this->camera = camera_; }
	void SetAnimation(Animation* animation) {animation_ = animation;}

	// getter
	const Vector3& GetScale() const { return transform.scale; }
	const Vector3& GetRotate() const { return transform.rotate; }
	const Vector3& GetTranslate() const { return transform.translate; }
};