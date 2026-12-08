#include "Object3D.h"
#include "Object3DManager.h"
#include "TextureManager.h"
#include "WinApp.h"
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <cassert>
#include "ModelManager.h"
#include "Camera.h"
#include "Model.h"
#include "Skeleton.h"

void Object3D::Initialize(Object3DManager* object3DManager)
{
	this->object3DManager = object3DManager;

	// WVP行列バッファの生成
	wvpResource = object3DManager->GetGraphicsDevice()->CreateBufferResource(sizeof(TransformationMatrix));
	// データを書き込むためのポインタを取得
	wvpResource->Map(0, nullptr, reinterpret_cast<void**>(&transformationMatrixData));
	//
	transformationMatrixData->WVP = MakeIdentity4x4();
	transformationMatrixData->World = MakeIdentity4x4();

	// 平行光源バッファの生成
	directionalLightResource = object3DManager->GetGraphicsDevice()->CreateBufferResource(sizeof(DirectionalLight));
	// データを書き込むためのポインタを取得
	directionalLightResource->Map(0, nullptr, reinterpret_cast<void**>(&directionalLightData));
	// 平行光源データの設定
	directionalLightData->color = { 1.0f, 1.0f, 1.0f, 1.0f };
	directionalLightData->direction = { 0.0f, -1.0f, 0.0f };
	directionalLightData->intensity = 1.0f;

	// transformの初期化
	transform = kDefaultTransform;
	/*cameraTransform = {
		.scale = {1.0f, 1.0f, 1.0f},
		.rotate = {0.3f, 0.0f, 0.0f},
		.translate = {0.0f, 4.0f, -10.0f}
	};*/
	this->camera = object3DManager->GetDefaultCamera();
}

//void Object3D::Update()
//{
//
//	Matrix4x4 localMatrix = MakeIdentity4x4();
//	if (model) {
//		localMatrix = model->GetRootNodeMatrix();
//	}
//
//	/*if (animation_ && model) {
//		animationTime_ += 1.0f / 60.0f;
//		animationTime_ = std::fmod(animationTime_, animation_->duration);
//		NodeAnimation& rootNodeAnimation = animation_->nodeAnimations[model->GetRootNodeName()];
//		Vector3 translate = CalculateValue(rootNodeAnimation.translate.keyframes, animationTime_);
//		Quaternion rotate = CalculateValue(rootNodeAnimation.rotate.keyframes, animationTime_);
//		Vector3 scale = CalculateValue(rootNodeAnimation.scale.keyframes, animationTime_);
//		localMatrix = MakeAffineMatrix(scale, rotate, translate);
//	}*/
//
//	// Transformの更新
//	Matrix4x4 worldMatrix = MakeAffineMatrix(transform.scale, transform.rotate, transform.translate);
//
//	Matrix4x4 worldViewProjectionMatrix;
//
//	if (camera) {
//		const Matrix4x4& viewProjectionMatrix = camera->GetViewProjectionMatrix();
//		worldViewProjectionMatrix = Multiply(worldMatrix, viewProjectionMatrix);
//	}
//	else {
//		worldViewProjectionMatrix = worldMatrix;
//	}
//	/*Matrix4x4 cameraMatrix = MakeAffineMatrix(cameraTransform.scale, cameraTransform.rotate, cameraTransform.translate);
//	Matrix4x4 viewMatrix = Inverse(cameraMatrix);
//	Matrix4x4 projectionMatrix = MakePerspectiveFovMatrix(0.45f, float(WinApp::kClientWidth) / float(WinApp::kClientHeight), 0.1f, 100.0f);*/
//	transformationMatrixData->WVP = Multiply(localMatrix, worldViewProjectionMatrix);
//	transformationMatrixData->World = Multiply(localMatrix, worldMatrix);
//
//	//transform.rotate.y = +1.0f;
//}

void Object3D::Update()
{
	Update(MakeAffineMatrix(transform.scale, transform.rotate, transform.translate));
}

void Object3D::Update(const Matrix4x4& worldMatrix)
{
	if (camera) {
		const Matrix4x4& viewProjectionMatrix =
			camera->GetViewProjectionMatrix();

		transformationMatrixData->WVP =
			Multiply(
				worldMatrix,
				viewProjectionMatrix
			);
	}
	else {
		transformationMatrixData->WVP =
			worldMatrix;
	}

	transformationMatrixData->World =
		worldMatrix;
}
	
void Object3D::Draw(const SkinCluster& skinCluster)
{
	object3DManager->GetGraphicsDevice()->GetCommandList()->SetGraphicsRootConstantBufferView(1, wvpResource->GetGPUVirtualAddress());
	object3DManager->GetGraphicsDevice()->GetCommandList()->SetGraphicsRootConstantBufferView(3, directionalLightResource->GetGPUVirtualAddress());

	if (model) {
		model->Draw(skinCluster);
	}
}

void Object3D::SetModel(const std::string& filePath)
{
			model = ModelManager::GetInstance()->FindModel(filePath);
}