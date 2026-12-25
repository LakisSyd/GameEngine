#pragma once
#include <dwrite.h>
#include <windows.h>
#include <vector>
#include <memory>
#include <optional>
#include <chrono>
#include <unordered_set>
#include <unordered_map>
#include "D3DClass.h"
#include "cameraclass.h"
#include "InputClass.h"
#include "Textureshaderclass.h"
#include "lightclass.h"
#include "LightShaderClass.h"
#include "assimpmodelclass.h"
#include "gameobject.h"
#include "SceneManager.h"
#include "WorldSpriteClass.h"
#include <EditorUI.h>
#include "ImGuizmo.h"
#include "GameSettings.h"
#include "PickingSystem.h"
#include "InputManager.h"
#include "CameraController.h"
#include "Multitextureshaderclass.h"
#include "LightMapShaderClass.h"
#include "NormalMapShaderClass.h"
#include "RenderTextureClass.h"
#include <BitmapClass.h>
#include "ShaderManager.h"
#include "FogShaderClass.h"
#include "FileSystem.h"
#include <clipplaneshaderclass.h>
#include "ReflectionShaderClass.h"
#include <colorshaderclass.h>
#include "WaterShaderClass.h"
#include "GlassShaderClass.h"
#include "ProjectionShaderClass.h"
#include "PBRShaderClass.h"
#include "TerrainBlendShaderClass.h"
#include "DebugPhysicsVisualizer.h"
#include "ShadowMap.h"
#include "ShadowShaderClass.h"
#include "CompartmentDebugRenderer.h"
#include "DragDropSystem.h"
#include "GameplayController.h"
#include "JobSystem.h"
#include "AssetsLoadSystem.h"
#include "AreaDebugRenderer.h"
#include "DWriteTextSystem.h"
#include "InteractionSystem.h"
#include "Gameplay/Interaction/TriggerZoneSystem.h"
#include "Gameplay/Interaction/TriggerActionSystem.h"
#include "Gameplay/Inventory/InventorySystem.h"
#include "Gameplay/Inventory/WeaponPickupSystem.h"
#include "Gameplay/Player/GameplayInputSystem.h"
#include "GameHud.h"
#include "DebugHud.h"
#include "OxygenGeneratorHud.h"
#include "GeneratorHud.h"
#include "DamageSystem.h"
#include "Gameplay/Repair/RepairSystem.h"
#include <Gameplay/Effects/ParticleSystem.h>
#include "DoorSystem.h"
#include "Gameplay/AI/Crew/CrewTaskCoordinator.h"
#include "Gameplay/AI/Decisions/NpcUtilitySystem.h"
#include "Gameplay/AI/Combat/NpcCombatSystem.h"
#include "../../GameTimer.h"
#include "../../WorldEventLog.h"
#include "NpcBattleOptions.h"
class Renderer;
class SkyShaderClass;
class GrassRenderer;
class NpcBattleDiagnostics;

const bool  FULL_SCREEN = false;
const bool  VSYNC_ENABLED = false;
const float SCREEN_DEPTH = 15.0f;
const float SCREEN_NEAR = 0.3f;

const float LIGHT_SPHERE_RADIUS = 0.3f;
const float OBJECT_SPHERE_RADIUS = 1.5f;
const float SPRITE_BASE_RADIUS_FACTOR = 0.5f;

class ApplicationClass
{
public:
    bool ReloadSkyBox(std::string newSkyboxPath);
    ID3D11ShaderResourceView* LoadSkyboxFromWorldSettings(ID3D11Device* device, ID3D11DeviceContext* context);
    ApplicationClass();
    ApplicationClass(const ApplicationClass&) = delete;
    ApplicationClass& operator=(const ApplicationClass&) = delete;
    ~ApplicationClass();

    bool Initialize(int screenWidth, int screenHeight, HWND hwnd,
        const NpcBattleOptions* battleOptions = nullptr);
    void CreatePhysicsTestScene();
    void Shutdown();
    bool Frame(float dt);
    bool BattleQaSucceeded() const { return m_battleQaSucceeded; }
    bool IsEditorMode() const { return m_engineMode == EngineMode::Editor; }
    void SyncCompartmentPositions();
    void UpdatePhysics(float dt);
    void UpdateWaterAnimation(float dt);
    void HandleCompartmentGizmo();
    void ProcessEditorRequests();
    void SpawnObjectFromRequest(const EditorUI::SpawnRequest& req);
    void SetInput(InputClass* input) { m_input = input; m_cameraController.SetInput(&m_inputManager, m_input, m_hwnd); }

private:
    bool m_isShutdown = true;
    // -- Методы рендеринга ----------------------------------------------------
    void Render3DObjects(ID3D11DeviceContext* context, const XMMATRIX& view, const XMMATRIX& proj);
    void RenderLightSources(ID3D11DeviceContext* context, const XMMATRIX& view, const XMMATRIX& proj);
    void RenderWorldSprites(ID3D11DeviceContext* context, const XMMATRIX& view, const XMMATRIX& proj);

    // -- Вспомогательные методы -----------------------------------------------
  

    // -- Обработка ввода ------------------------------------------------------
    void HandleDragDrop();

    // -- Вспомогательные методы drag-and-drop ---------------------------------
  
    void StartDraggingSprite(int index, const CameraClass::Ray& pickRay, const XMFLOAT3& spritePos);
    void StartDraggingObject(int index, const CameraClass::Ray& pickRay, const XMFLOAT3& objPos, const XMFLOAT3& hitPos);
    void UpdateDraggedPosition(const CameraClass::Ray& ray);
    void StopDragging();

    XMMATRIX BuildReflectionMatrix(CameraClass* camera, float reflectY);

    void CreateTestSubmarine();

    void Render3DObjectsExcluding(ID3D11DeviceContext* context,
        const XMMATRIX& view,
        const XMMATRIX& proj,
        int excludeIndex);

private:


	HWND m_hwnd = nullptr;  // Сохранение HWND для использования в других методах

    void Render3DObjectsToShadowMap(
        ID3D11DeviceContext* context,
        const XMMATRIX& lightViewProj);

    void RenderCompartmentCornerHandles();

    void RenderCompoundCornerHandles();

    void RefreshRigidBodyExternal(ECSRegistry& registry, Entity entity, RigidBodyComponent* rb);

    void SpawnTestBot(ECSRegistry& registry, const XMFLOAT3& pos);

    void UpdateCameraControlMode();
    void SetupTestRifleVisuals();
    void RemoveTestRifleVisuals();
    void UpdateTestRifleVisuals();
    void UpdateNpcWeaponVisuals();
    bool PrepareBattleQa();
    bool LoadBattleQaScript(const std::vector<Entity>& iridian,
        const std::vector<Entity>& sirius, const std::vector<Entity>& player);
    void ApplyBattleQaScript(unsigned int tick);
    float BeginBattleQaTick();
    bool FinishBattleQaTick();
    static bool MoveDebugCharacter(ECSRegistry& registry, Entity entity,
        const DirectX::XMFLOAT3& position);
    struct BattleScriptAction
    {
        enum class Type { Move, Reload, Hold, Resume, Magazine, Damage, WalkTo, Fire }
            type = Type::Move;
        unsigned int tick = 0;
        Entity entity = INVALID_ENTITY;
        DirectX::XMFLOAT3 position{};
        int rounds = 0;
        float damage = 0.0f;
        std::uint8_t bodyPart = 0;
        bool accepted = false;
    };
    std::optional<NpcBattleOptions> m_battleOptions;
    std::unique_ptr<NpcBattleDiagnostics> m_battleDiagnostics;
    std::vector<BattleScriptAction> m_battleScript;
    std::size_t m_nextBattleAction = 0;
    unsigned int m_battleFrame = 0;
    bool m_battleQaSucceeded = false;
    std::chrono::steady_clock::time_point m_battleBegin{};
    std::chrono::steady_clock::time_point m_battleTickStart{};
    double m_battleStepTotalMs = 0.0;
    double m_battleStepPeakMs = 0.0;
    double m_battleSteadyStepPeakMs = 0.0;
    unsigned int m_battleSteadyStepPeakFrame = 0;
    double m_battleBeforePhysicsMs = 0.0;
    double m_battlePhysicsMs = 0.0;
    double m_battleSceneMs = 0.0;
    double m_battleAfterSceneMs = 0.0;
    struct BattleFrameTiming
    {
        unsigned int frame = 0;
        double stepMs = 0.0;
        double beforePhysicsMs = 0.0;
        double physicsMs = 0.0;
        double sceneMs = 0.0;
        double afterSceneMs = 0.0;
        double assetJobsMs = 0.0;
        double npcLogicMs = 0.0;
        double controllerMs = 0.0;
        double animationControllerMs = 0.0;
        double npcUtilityMs = 0.0;
        double npcCrewMs = 0.0;
        double npcPerceptionMs = 0.0;
        double npcSquadMs = 0.0;
        double npcCoverMs = 0.0;
        double npcStateMs = 0.0;
        double stateSpawnMs = 0.0;
        double stateRoomMs = 0.0;
        double stateUpdateNpcMs = 0.0;
        double navBuildMs = 0.0;
        double navFingerprintMs = 0.0;
        double animationMs = 0.0;
        double npcPoseMs = 0.0;
        double weaponIkMs = 0.0;
    };
    BattleFrameTiming m_battleCurrentTiming{};
    std::vector<BattleFrameTiming> m_battleSlowFrames;
    std::uint64_t m_battleLastAnimationNs = 0;
    std::uint64_t m_battleLastNpcPoseNs = 0;
    std::uint64_t m_battleLastWeaponIkNs = 0;
    std::uint64_t m_battleLastNpcUtilityNs = 0;
    std::uint64_t m_battleLastNpcCrewNs = 0;
    std::uint64_t m_battleLastNpcPerceptionNs = 0;
    std::uint64_t m_battleLastNpcSquadNs = 0;
    std::uint64_t m_battleLastNpcCoverNs = 0;
    std::uint64_t m_battleLastNpcStateNs = 0;
    std::uint64_t m_battleLastStateSpawnNs = 0;
    std::uint64_t m_battleLastStateRoomNs = 0;
    std::uint64_t m_battleLastStateUpdateNpcNs = 0;
    std::uint64_t m_battleLastNavBuildNs = 0;
    std::uint64_t m_battleLastNavFingerprintNs = 0;
    std::uint64_t m_battleCpuBegin100ns = 0;
    std::unordered_set<Entity> m_loadedWeaponProfiles;
    struct WeaponViewSnapshot
    {
        PlayCameraComponent camera;
        DirectX::XMFLOAT3 armsCameraOffset{};
        DirectX::XMFLOAT3 armsRotationOffset{};
        DirectX::XMFLOAT3 armsScale{ 1.0f, 1.0f, 1.0f };
        float lookUpLimit = 65.0f;
        float lookDownLimit = 70.0f;
        bool hasCamera = false;
        bool hasArms = false;
    };
    std::unordered_map<Entity, WeaponViewSnapshot> m_weaponViewSnapshots;
    Entity m_activeWeaponView = INVALID_ENTITY;


    ShadowMap* m_shadowMap = nullptr;
    ShadowShaderClass* m_shadowShader = nullptr;

    // -- Ядро Direct3D --------------------------------------------------------
    std::unique_ptr<D3DClass> m_direct3D;

    // -- Камера и ввод -------------------------------------------------------
    std::unique_ptr<CameraClass> m_camera;
    InputClass* m_input = nullptr;

    // -- Render-to-Texture ---------------------------------------------------
    RenderTextureClass* m_renderTexture = nullptr;
    RenderTextureClass* m_reflectionTexture = nullptr;
    RenderTextureClass* m_refractionTexture = nullptr;
    BitmapClass* m_renderQuad = nullptr;


    //System
    std::unique_ptr<DragDropSystem> m_dragDropSystem;
    Renderer* m_renderer = nullptr;
    // -- Базовые модели -----------------------------------------------------
    AssimpModelClass* m_mainModel = nullptr;
    AssimpModelClass* m_lightSphereModel = nullptr;

	AssimpModelClass* m_boxModel = nullptr;
	AssimpModelClass* m_capsuleModel = nullptr;
    // -- Сцена ----------------------------------------------------------------
    SceneManager            m_sceneManager;
    std::vector<GameObject> m_lightSpheres;

    // -- Шейдеры (указатели принадлежат ShaderManager) -----------------------
    TextureShaderClass* m_textureShader = nullptr;
    LightShaderClass* m_lightShader = nullptr;
    MultiTextureShaderClass* m_multiTextureShader = nullptr;
    LightMapShaderClass* m_lightMapShader = nullptr;
    NormalMapShaderClass* m_normalMapShader = nullptr;
    FogShaderClass* m_fogShader = nullptr;
    ClipPlaneShaderClass* m_ClipPlaneShader = nullptr;
    WaterShaderClass* m_WaterShader = nullptr;
    GlassShaderClass* m_glassShader = nullptr;
    ReflectionShaderClass* m_reflectionShader = nullptr;
    projectionShaderClass* m_projectionShader = nullptr;
    PBRShaderClass* m_pbrShader = nullptr;
    TerrainBlendShaderClass* m_terrainBlendShader = nullptr;
    SkyShaderClass* m_SkyShader = nullptr;

    // -- Размеры экрана -------------------------------------------------------
    int m_screenWidth = 0;
    int m_screenHeight = 0;

    // -- Матрицы кадра --------------------------------------------------------
    XMMATRIX m_viewMatrix = XMMatrixIdentity();
    XMMATRIX m_projMatrix = XMMatrixIdentity();

    // -- Состояние активного перетаскивания -----------------------------------
    bool     m_isDragging = false;
    int      m_draggedObjectIndex = -1;
    int      m_draggedLightIndex = -1;
    int      m_draggedSpriteIndex = -1;
    float    m_dragDistance = 0.0f;
    XMFLOAT3 m_dragOffset = { 0, 0, 0 };

    PickingSystem::PickResult m_pendingPickResult;

    // -- Подсистемы -----------------------------------------------------------
    PickingSystem m_pickingSystem;
    InputManager  m_inputManager;

    // -- Редактор -------------------------------------------------------------
    EditorUI m_editorUI;
    ColorShaderClass* m_colorShader = nullptr;
    // -- Материал по умолчанию ------------------------------------------------
    MaterialClass* m_defaultMaterial = nullptr;

    // Фоллбек-текстура для defaultMaterial (stone.tga)
    // MaterialClass не владеет текстурами, поэтому освобождаем отдельно.
    TextureClass* m_defaultTexture = nullptr;
    TextureClass* m_crackDecalTexture = nullptr;

    // -- Файловая система -----------------------------------------------------
    std::unique_ptr<FileSystem> m_gameFs;

    ECSRegistry m_registry;
    DebugPhysicsVisualizer* m_debugVisualizer = nullptr;
    private:
        PhysicsDebugRenderer* m_physicsDebugRenderer = nullptr;
        PhysicsDebugSettings m_physicsDebugSettings;  // Настройки

    
        CompartmentDebugRenderer* m_compartmentRenderer = nullptr;

    ID3D11RasterizerState* m_wireframeRS = nullptr;

	Entity TestEntity = INVALID_ENTITY;

    CameraController m_cameraController;

    EngineMode m_engineMode = EngineMode::Editor;

	GamePlayController m_gameplayController;
    GameHud m_gameHud;
    OxygenGeneratorHud m_oxygenGeneratorHud;
    GeneratorHud m_generatorHud;
  
    ID3D11ShaderResourceView* m_skySRV = nullptr;  // ?? НОВОЕ

    bool m_wasF5Down = false;
    bool m_startArenaPlay = false;
    bool m_weaponQA = false;
    bool m_weaponDemo = false;
    int m_weaponQAFrame = 0;
    void UpdateWeaponQAInput();
    void CaptureWeaponQAFrame();
    bool m_wasF1Down = false;
    bool m_wasF2Down = false;
    bool m_inventoryKeyDown = false;
    bool m_inventoryReleasePending = false;
    bool m_wasF6Down = false;
    bool m_wasDamageTestDown = false;
    // In normal player mode F2 switches between camera and ImGui. Observer
    // mode and NPC Studio route the mouse automatically by ImGui hover/capture.
    bool m_playUiCursorActive = false;
    Entity m_worldRifleVisual = INVALID_ENTITY;
    Entity m_firstPersonRifleVisual = INVALID_ENTITY;
    Entity m_firstPersonArms = INVALID_ENTITY;

    JobSystem m_jobSystem;

    AssetLoadSystem m_assetLoadSystem;
    GrassRenderer* m_grassRenderer = nullptr;

    DWriteTextSystem dwrite_text;

    EventQueue m_events;
    InteractionSystem m_interactionSystem;
    TriggerZoneSystem m_triggerZoneSystem;
    TriggerActionSystem m_triggerActionSystem;
    WeaponPickupSystem m_weaponPickupSystem;
    GameplayInputSystem m_gameplayInputSystem;
    DoorSystem m_doorSystem;
    DamageSystem m_damageSystem;
    RepairSystem m_repairSystem;
    ParticleSystem m_particleSystem;
    // Высокоуровневый «выбор намерения» NPC: сравнивает полезность ремонта,
    // пробоины, тушения и прочих задач до выполнения StateSystem.
    NpcUtilitySystem m_npcUtilitySystem;

	AreaDebugRenderer m_areaDebugRenderer;
    GameTimer timer;
    WorldEventLog m_worldEventLog;
};

bool RayIntersectsSphere(const CameraClass::Ray& ray, const XMFLOAT3& center, float radius);
