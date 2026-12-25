#include "applicationclass.h"
#include "ItemDropSystem.h"
#include "Gameplay/Inventory/HeldPropSystem.h"
#include <algorithm>
#include <cctype>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>
#include "FileSystem.h"
#include "PhysicsSystem.h"
#include "helper.h"
#include "TimeManager.h"
#include "PressureSystem.h"
#include "SubmarineJointSystem.h"
#include "FloodingSystem.h"

#include "JointConnectionSystem.h"
#include "SubmarineSystem.h"
#include "PhysicsWorld.h"
#include "Physics/CharacterRagdoll.h"
#include "Renderer.h"
#include "SkyShaderClass.h"
#include <stb_image.h>
#include "CharacterSpawnSystem.h"
#include "CharacterMovementSystem.h"
#include "CharacterControllerSystem.h"
#include "AnimationController.h"
#include "../Render/Grass/GrassRenderer.h"
#include "WorldAreaComponent.h"
#include "DWriteTextSystem.h"
#include "../ECS/System/MeshCuttingTest.h"
#include "Gameplay/Combat/WeaponSystem.h"
#include "Gameplay/Combat/PlayerPunchSystem.h"
#include "Animation/WeaponIKSystem.h"
#include "Gameplay/Player/FirstPersonViewSystem.h"
#include "Gameplay/AI/NpcLogicFlow.h"
#include "Gameplay/Medical/MedicalTreatment.h"
#include "Gameplay/AI/Navigation/NpcNavMeshSystem.h"
#include "Gameplay/AI/Debug/NpcSimulationStudio.h"
#include "Gameplay/AI/Debug/NpcBattleDiagnostics.h"
#include "CharacterBodyDebug.h"
#include "Gameplay/AI/Debug/NpcCombatDebugCommandSystem.h"
#include "Gameplay/AI/Lifecycle/NpcPlaySessionReset.h"

// ============================================================================
// Конструктор — все поля инициализируются в заголовке (= nullptr / = 0)
// ============================================================================

ApplicationClass::ApplicationClass()
    : m_assetLoadSystem(m_jobSystem)
{
}

ApplicationClass::~ApplicationClass()
{
    Shutdown();
}


std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty())
        return {};

    const int length = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0)
        return {};

    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}
ID3D11ShaderResourceView* LoadEquirectangularHDR(
    ID3D11Device* device,
    ID3D11DeviceContext* context,
    const std::string& path)
{
    int width = 0, height = 0, channels = 0;

    // stb_image загружает HDR в float формате (32-bit per channel)
    float* hdrData = stbi_loadf(path.c_str(), &width, &height, &channels, 3);
    if (!hdrData)
    {
        OutputDebugStringA(("Failed to load HDR: " + path + "\n").c_str());
        return nullptr;
    }

    std::vector<float> rgba(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    for (int i = 0; i < width * height; ++i)
    {
        rgba[i * 4 + 0] = hdrData[i * 3 + 0];
        rgba[i * 4 + 1] = hdrData[i * 3 + 1];
        rgba[i * 4 + 2] = hdrData[i * 3 + 2];
        rgba[i * 4 + 3] = 1.0f;
    }

    // Создаём 2D HDR texture. R32G32B32A32 is broadly supported by D3D11 SRVs.
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;

    D3D11_SUBRESOURCE_DATA initData = {};
    initData.pSysMem = rgba.data();
    initData.SysMemPitch = width * 4 * sizeof(float);

    ID3D11Texture2D* tex2D = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &initData, &tex2D)))
    {
        stbi_image_free(hdrData);
        return nullptr;
    }

    // Создаём SRV
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;

    ID3D11ShaderResourceView* srv = nullptr;
    if (FAILED(device->CreateShaderResourceView(tex2D, &srvDesc, &srv)))
    {
        tex2D->Release();
        stbi_image_free(hdrData);
        return nullptr;
    }

    tex2D->Release();
    stbi_image_free(hdrData);
    return srv;
}

bool ApplicationClass::ReloadSkyBox(std::string newSkyboxPath)
{
    ID3D11ShaderResourceView* newSkySRV = LoadEquirectangularHDR(
        m_direct3D->GetDevice(),
        m_direct3D->GetDeviceContext(),
        newSkyboxPath);

    if (!newSkySRV)
    {
        OutputDebugStringA(("ReloadSkyBox failed: " + newSkyboxPath + "\n").c_str());
        return false;
    }

    if (m_skySRV)
    {
        m_skySRV->Release();
        m_skySRV = nullptr;
    }

    m_skySRV = newSkySRV;

    if (m_SkyShader)
        m_SkyShader->SetSkyTexture(m_skySRV);

    if (m_pbrShader)
        m_pbrShader->SetEnvironmentMap(m_skySRV);

    return true;
}


ID3D11ShaderResourceView* ApplicationClass::LoadSkyboxFromWorldSettings(
    ID3D11Device* device,
    ID3D11DeviceContext* context)
{
    const auto& world = m_sceneManager.GetWorldSettings();

    if (auto* srv = LoadEquirectangularHDR(
        device,
        context,
        world.skyboxPath);
        srv)
    {
        return srv;
    }

    OutputDebugStringA(("Failed to load HDR skybox from WorldSettings: " + world.skyboxPath + "\n").c_str());
    return nullptr;
}



// ============================================================================
// Initialize
// ============================================================================
bool ApplicationClass::Initialize(int screenWidth, int screenHeight, HWND hwnd,
    const NpcBattleOptions* battleOptions)
{
    Shutdown();
    m_battleOptions.reset();
    if (battleOptions)
        m_battleOptions = *battleOptions;
    m_isShutdown = false;
    struct InitializationGuard
    {
        ApplicationClass* owner = nullptr;
        bool committed = false;
        ~InitializationGuard() { if (!committed) owner->Shutdown(); }
    } initializationGuard{ this };

    m_hwnd = hwnd;
    m_screenWidth = screenWidth;
    m_screenHeight = screenHeight;

    const auto initializationError = [&](const wchar_t* message) {
        if (m_battleOptions)
            std::fprintf(stderr, "NPC battle: %ls\n", message);
        else
            MessageBox(hwnd, message, L"Error", MB_OK);
    };

    // -- Direct3D -------------------------------------------------------------
    m_direct3D = std::make_unique<D3DClass>();
    if (!m_direct3D) return false;

    if (!m_direct3D->Initialize(screenWidth, screenHeight, VSYNC_ENABLED, hwnd,
        FULL_SCREEN, SCREEN_DEPTH, SCREEN_NEAR))
    {
        initializationError(L"Failed to initialize Direct3D");
        return false;
    }


    {
        D3D11_RASTERIZER_DESC rsDesc = {};
        rsDesc.FillMode = D3D11_FILL_WIREFRAME;  // < КЛЮЧЕВОЙ ПАРАМЕТР
        rsDesc.CullMode = D3D11_CULL_NONE;        // Не отсекать грани (видно изнутри)
        rsDesc.FrontCounterClockwise = FALSE;
        rsDesc.DepthBias = 0;
        rsDesc.SlopeScaledDepthBias = 0.0f;
        rsDesc.DepthClipEnable = TRUE;
        rsDesc.ScissorEnable = FALSE;
        rsDesc.MultisampleEnable = FALSE;
        rsDesc.AntialiasedLineEnable = TRUE;      // Сглаживание линий (опционально)

        DX_CHECK(m_direct3D->GetDevice()->CreateRasterizerState(&rsDesc, &m_wireframeRS));
    }

    // -- Файловая система -----------------------------------------------------
    m_gameFs = std::make_unique<FileSystem>(fs::current_path() / "assets");
    m_gameFs->ScanFileSystem();

    // -- EditorUI -------------------------------------------------------------
    if (!m_editorUI.Initialize(hwnd, m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(), m_gameFs.get()))
        return false;
    if (m_battleOptions)
        ImGui::GetIO().IniFilename = nullptr;

    // -- Камера ---------------------------------------------------------------
    m_camera = std::make_unique<CameraClass>();
    if (!m_camera) return false;
    m_camera->SetPosition(0.0f, 2.0f, -10.0f);
    m_camera->SetRotation(0.0f, 0.0f, 0.0f);
    m_cameraController.SetCamera(m_camera.get());
    m_cameraController.SetInput(&m_inputManager, m_input, m_hwnd);
    m_editorUI.SetCameraController(&m_cameraController);

    // -- Fallback модель (для SpawnObject без указания модели) -----------------
 
    // -- Модель для сфер-индикаторов света ------------------------------------
    m_lightSphereModel = new AssimpModelClass;
    if (!m_lightSphereModel->Initialize(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(),
        "assets/model/sphere.obj", "assets/texture/stone.tga"))
    {
        initializationError(L"Failed to load light sphere model");
        return false;
    }

    m_sceneManager.SetLightModel(m_lightSphereModel);
    m_sceneManager.SetFallbackModel(m_lightSphereModel);
    m_sceneManager.SetGraphicsDevice(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext());
    m_sceneManager.SetAssetLoadSystem(&m_assetLoadSystem);
  


    // -- Загрузка всех шейдеров -----------------------------------------------
    auto& sm = ShaderManager::Get();
    m_textureShader = sm.Load<TextureShaderClass>("texture", m_direct3D->GetDevice(), hwnd);

    m_multiTextureShader = sm.Load<MultiTextureShaderClass>("multitex", m_direct3D->GetDevice(), hwnd);
    m_lightMapShader = sm.Load<LightMapShaderClass>("lightmap", m_direct3D->GetDevice(), hwnd);
    m_normalMapShader = sm.Load<NormalMapShaderClass>("normalmap", m_direct3D->GetDevice(), hwnd);
    m_fogShader = sm.Load<FogShaderClass>("fog", m_direct3D->GetDevice(), hwnd);
    m_ClipPlaneShader = sm.Load<ClipPlaneShaderClass>("clip", m_direct3D->GetDevice(), hwnd);
    m_colorShader = sm.Load<ColorShaderClass>("color", m_direct3D->GetDevice(), hwnd);
    m_WaterShader = sm.Load<WaterShaderClass>("water", m_direct3D->GetDevice(), hwnd);
    m_reflectionShader = sm.Load<ReflectionShaderClass>("reflection", m_direct3D->GetDevice(), hwnd);
    m_glassShader = sm.Load<GlassShaderClass>("glass", m_direct3D->GetDevice(), hwnd);
    m_projectionShader = sm.Load<projectionShaderClass>("projection", m_direct3D->GetDevice(), hwnd);
    m_lightShader = sm.Load<LightShaderClass>("light", m_direct3D->GetDevice(), hwnd);
    m_pbrShader = sm.Load<PBRShaderClass>("pbr", m_direct3D->GetDevice(), hwnd);
    m_terrainBlendShader = sm.Load<TerrainBlendShaderClass>("terrain_blend", m_direct3D->GetDevice(), hwnd);
    m_SkyShader = sm.Load<SkyShaderClass>("sky",m_direct3D->GetDevice(), hwnd);

    if (!m_textureShader || !m_multiTextureShader || !m_lightMapShader ||
        !m_normalMapShader || !m_fogShader || !m_ClipPlaneShader ||
        !m_colorShader || !m_WaterShader || !m_reflectionShader ||
        !m_glassShader || !m_projectionShader || !m_lightShader ||
        !m_pbrShader || !m_terrainBlendShader || !m_SkyShader)
    {
        OutputDebugStringA(
            "Application initialization aborted: one or more required shaders failed.\n");
        return false;
    }

    

    m_physicsDebugRenderer = new PhysicsDebugRenderer();
    if (!m_physicsDebugRenderer->Initialize(m_direct3D->GetDevice()))
    {
        initializationError(L"Failed to initialize PhysicsDebugRenderer");
        return false;
    }

  

    m_compartmentRenderer = new CompartmentDebugRenderer();
    if (!m_compartmentRenderer->Initialize(m_direct3D->GetDevice()))
    {
        initializationError(L"Failed to initialize CompartmentDebugRenderer");
        return false;
    }

    if (!m_areaDebugRenderer.Initialize(m_direct3D->GetDevice()))
    {
        initializationError(L"Failed to initialize AreaDebugRenderer");
        return false;
    }
    // Инициализируем физику
    if (!PhysicsSystem::InitializeWorld())
    {
        initializationError(L"Failed to initialize Bullet Physics");
        return false;
    }


    m_shadowMap = new ShadowMap();
    if (!m_shadowMap->Initialize(m_direct3D->GetDevice(), 1024, 1024))
    {
        initializationError(L"Failed to init ShadowMap");
        return false;
    }

    // ==========================================================
    // SHADOW SHADER
    // ==========================================================
    m_shadowShader = new ShadowShaderClass();
    if (!m_shadowShader->Initialize(m_direct3D->GetDevice(), hwnd))
    {
        initializationError(L"Failed to init ShadowShader");
        return false;
    }

    XMVECTOR lightPos = XMVectorSet(10, 20, -10, 1);
    XMVECTOR lightTarget = XMVectorSet(0, 0, 0, 1);
    XMVECTOR up = XMVectorSet(0, 1, 0, 0);

    XMMATRIX lightView = XMMatrixLookAtLH(lightPos, lightTarget, up);

    // ?? FIX: Расширяем ортогональную проекцию (была 30x30, теперь 50x50)
    // Это позволит охватить все объекты
    XMMATRIX lightProj = XMMatrixOrthographicLH(100, 100, 0.5f, 200.0f);

    m_shadowMap->SetLightViewProjection(lightView, lightProj);
    // Создаём тестовую физическую сцену
   // CreatePhysicsTestScene();



    // Создаём визуализатор отладочных контактов
    m_debugVisualizer = new DebugPhysicsVisualizer();


    if (!m_textureShader || !m_lightShader || !m_pbrShader || !m_terrainBlendShader ||
        !m_multiTextureShader || !m_lightMapShader || !m_normalMapShader)
    {
        OutputDebugStringA("One or more critical shaders failed to load. Initialize() abort.\n");
        return false;
    }
    // Damage decals are data masks, so they must stay linear (forceSRGB=false).
    m_crackDecalTexture = new TextureClass();
    if (m_crackDecalTexture->Initialize(
        m_direct3D->GetDevice(),
        m_direct3D->GetDeviceContext(),
        "assets/texture/hull_crack_decal.png",
        false))
    {
        m_pbrShader->SetCrackTexture(m_crackDecalTexture->GetTexture());
    }
    else
    {
        OutputDebugStringA("[DamageDecal] Failed to load hull crack mask.\n");
        delete m_crackDecalTexture;
        m_crackDecalTexture = nullptr;
    }
    // -- Render-to-texture для отражения и преломления -------------------------
    m_reflectionTexture = new RenderTextureClass;
    if (!m_reflectionTexture->Initialize(m_direct3D->GetDevice(), 512, 512, SCREEN_DEPTH, SCREEN_NEAR, 1))
    {
        initializationError(L"Failed to initialize ReflectionTexture");
        return false;
    }

    m_refractionTexture = new RenderTextureClass;
    if (!m_refractionTexture->Initialize(m_direct3D->GetDevice(), 512, 512, SCREEN_DEPTH, SCREEN_NEAR, 1))
    {
        initializationError(L"Failed to initialize RefractionTexture");
        return false;
    }

    m_sceneManager.SetRefractionSRV(m_refractionTexture->GetShaderResourceView());





   

	
 

    m_editorUI.RefreshShaderList();

    // -- Сферы-индикаторы для источников света --------------------------------
    m_sceneManager.SetupLightSpheres(m_lightSpheres, m_lightSphereModel);

    // -- Один источник света по умолчанию -------------------------------------


    // -- Default material для всех объектов без ручного назначения ---------
    // Раньше было: создавали Material, но не инициализировали/не назначали.
    // Из-за этого у объектов shader оставался nullptr, и модель "не видна",
    // пока не сменишь shader в UI (SetObjectShader создаёт material).
    m_defaultMaterial = new MaterialClass();
    if (!m_defaultMaterial->Initialize(m_direct3D->GetDevice(), L"DefaultMaterial"))
    {
        OutputDebugStringA("Failed to initialize m_defaultMaterial\n");
        return false;
    }

    // World geometry should react to the sun and receive shadows by default.
    // TextureShader stays available as an explicit unlit mode.
    m_defaultMaterial->SetShader(m_lightShader);

    // Базовая текстура-заглушка (если у модели нет embedded albedo).
    {
        m_defaultTexture = new TextureClass();
        if (m_defaultTexture->Initialize(
            m_direct3D->GetDevice(),
            m_direct3D->GetDeviceContext(),
            "assets/texture/stone.tga"))
        {
            m_defaultMaterial->SetMainTexture(m_defaultTexture);
            m_defaultMaterial->fallbackTextures = true;
        }
        else
        {
            delete m_defaultTexture;
            m_defaultTexture = nullptr;
        }
    }

    m_sceneManager.SetDefaultMaterial(m_defaultMaterial);


    m_boxModel = new AssimpModelClass;
    if (!m_boxModel->Initialize(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(),
        "assets/model/sphere.obj", "assets/texture/stone.tga")) // или используй stone.tga
    {
        // Если куба нет — можно временно использовать сферу, но будет неточно
        OutputDebugStringA("Warning: Failed to load cube.obj for debug visualizer\n");
        delete m_boxModel;
        m_boxModel = m_mainModel; // fallback на сферу
    }

    // -- Модель для капсул (опционально) -----------------------------
    m_capsuleModel = new AssimpModelClass;
    if (!m_capsuleModel->Initialize(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(),
        "assets/model/capsule.obj", "assets/texture/wireframe.tga"))
    {
        OutputDebugStringA("Warning: Failed to load capsule.obj, capsule debug disabled\n");
        delete m_capsuleModel;
        m_capsuleModel = nullptr;
    }

    // -- Render-to-texture для Scene Preview ----------------------------------
    m_renderTexture = new RenderTextureClass;
    if (!m_renderTexture->Initialize(m_direct3D->GetDevice(), 512, 512, SCREEN_DEPTH, SCREEN_NEAR, 1))
    {
        initializationError(L"Failed to initialize RenderTexture");
        return false;
    }

    m_renderQuad = new BitmapClass;
    if (!m_renderQuad->Initialize(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(),
        screenHeight, screenWidth, 256, 256))
    {
        initializationError(L"Failed to initialize RenderQuad");
        return false;
    }
    m_renderQuad->SetRenderLocation(10, 10);

m_renderer = new Renderer(
        m_direct3D.get(),           // D3DClass*
        m_camera.get(),             // CameraClass*
        &m_sceneManager,            // SceneManager*
        m_shadowMap                 // ShadowMap*
    );

    // Теперь можно безопасно настраивать шейдеры:
    m_renderer->SetLightShader(m_lightShader);
    m_renderer->SetPBRShader(m_pbrShader);
    m_renderer->SetSkyShader(m_SkyShader);
    m_renderer->SetDefaultMaterial(m_defaultMaterial);
    m_renderer->SetTextureShader(m_textureShader);
    m_renderer->SetColorShader(m_colorShader);
    m_renderer->SetShadowShader(m_shadowShader);

    // Настройка рендер-текстур:
    m_renderer->SetRenderTextures(
        m_reflectionTexture,
        m_refractionTexture,
        m_renderTexture);

    // Отладочные рендереры:
    m_renderer->SetPhysicsDebugRenderer(m_physicsDebugRenderer);
    m_renderer->SetCompartmentRenderer(m_compartmentRenderer);
    m_renderer->SetWireframeRS(m_wireframeRS);

    m_grassRenderer = new GrassRenderer();
    if (m_grassRenderer->Initialize(
        m_direct3D->GetDevice(),
        m_direct3D->GetDeviceContext()))
    {
        m_renderer->SetGrassRenderer(m_grassRenderer);
    }
    else
    {
        OutputDebugStringA("Warning: GrassRenderer prototype failed to initialize\n");
        delete m_grassRenderer;
        m_grassRenderer = nullptr;
    }

   
    m_dragDropSystem = std::make_unique<DragDropSystem>(
        m_camera.get(), &m_inputManager, m_input, &m_editorUI, &m_sceneManager);

    m_skySRV = LoadSkyboxFromWorldSettings(
        m_direct3D->GetDevice(),
        m_direct3D->GetDeviceContext());

    if (!m_skySRV)
    {
        OutputDebugStringA("?? Warning: Failed to load skybox, using fallback\n");
        // Можно создать заглушку или продолжить без неба
    }
    else
    {
    }

    // Передаём в рендерер
    if (m_renderer && m_SkyShader)
    {
        m_renderer->SetSkyShader(m_SkyShader);
        m_SkyShader->SetSkyTexture(m_skySRV);  // < Новый метод в шейдере
    }

   

  

    dwrite_text.Initialize();
 

    dwrite_text.InitializeRenderTarget(m_direct3D->GetSwapChain());

	if (!m_jobSystem.Initialize(4))
		return false;


	m_sceneManager.SpawnSprite(m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(), "assets/texture/sprite_test.png", 0, 0, 0, 1, 1);


    if (m_battleOptions && !PrepareBattleQa())
        return false;
    initializationGuard.committed = true;
    if (m_battleOptions)
        return true;
    m_weaponQA = std::wcsstr(GetCommandLineW(), L"--weapon-qa") != nullptr ||
        std::wcsstr(GetCommandLineW(), L"--pose-review") != nullptr;
    m_weaponDemo = m_weaponQA || std::wcsstr(GetCommandLineW(), L"--weapon-demo") != nullptr;
    const bool combatArena =
        std::wcsstr(GetCommandLineW(), L"--combat-arena") != nullptr;
    if (m_weaponDemo || combatArena)
    {
        // Удобный воспроизводимый вход для проверки тактики и CI-прогона.
        const char* demoScene = combatArena ? SceneManager::CombatArenaFilename
            : fs::exists("Weapon_IK_Demo.json") ? "Weapon_IK_Demo.json" : "levels/scene.json";
        if (!m_sceneManager.LoadScene(demoScene, m_direct3D->GetDevice(), m_direct3D->GetDeviceContext()))
            return false;
        m_cameraController.SetPlayViewMode(CameraController::PlayViewMode::ThirdPerson);
        m_cameraController.SetThirdPersonDistance(4.0f);
        m_cameraController.SetFollowPitch(5.0f);
    }
    return true;
}






// ============================================================================
// Shutdown
// ============================================================================
void ApplicationClass::Shutdown()
{
    if (m_isShutdown)
        return;
    m_isShutdown = true;
    if (m_battleOptions)
    {
        m_battleDiagnostics.reset();
        NpcNavMeshSystem::SetBattleClock(-1.0);
    }

    m_jobSystem.Shutdown();
    m_jobSystem.ExecuteMainThreadJobs();

    m_areaDebugRenderer.Shutdown();

    if (m_renderer)
        m_renderer->SetGrassRenderer(nullptr);

    if (m_grassRenderer)
    {
        m_grassRenderer->Shutdown();
        delete m_grassRenderer;
        m_grassRenderer = nullptr;
    }

    if (m_direct3D && m_direct3D->GetDeviceContext())
    {
        m_direct3D->GetDeviceContext()->ClearState();
        m_direct3D->GetDeviceContext()->Flush();
    }

    // ECS owns Bullet actions, constraints, bodies and shapes. Release them in
    // dependency order while the world is still alive, then destroy the world.
    m_sceneManager.Clear();
    m_sceneManager.SetGraphicsDevice(nullptr, nullptr);
    PhysicsWorld::Get().Shutdown();

    if (m_lightSphereModel)
    {
        m_lightSphereModel->Shutdown();
        delete m_lightSphereModel;
        m_lightSphereModel = nullptr;
    }

    ShaderManager::Get().Shutdown();
    if (m_crackDecalTexture)
    {
        m_crackDecalTexture->Shutdown();
        delete m_crackDecalTexture;
        m_crackDecalTexture = nullptr;
    }

    m_assetLoadSystem.Shutdown();

    if (m_defaultMaterial)
    {
        m_defaultMaterial->Shutdown();
        delete m_defaultMaterial;
        m_defaultMaterial = nullptr;
    }

    if (m_defaultTexture)
    {
        m_defaultTexture->Shutdown();
        delete m_defaultTexture;
        m_defaultTexture = nullptr;
    }

    if (m_reflectionTexture)
    {
        m_reflectionTexture->Shutdown();
        delete m_reflectionTexture;
        m_reflectionTexture = nullptr;
    }

    if (m_refractionTexture)
    {
        m_refractionTexture->Shutdown();
        delete m_refractionTexture;
        m_refractionTexture = nullptr;
    }

    if (m_compartmentRenderer)
    {
        m_compartmentRenderer->Shutdown();
        delete m_compartmentRenderer;
        m_compartmentRenderer = nullptr;
    }

    if (m_physicsDebugRenderer)
    {
        m_physicsDebugRenderer->Shutdown();
        delete m_physicsDebugRenderer;
        m_physicsDebugRenderer = nullptr;
    }

    if (m_renderTexture)
    {
        m_renderTexture->Shutdown();
        delete m_renderTexture;
        m_renderTexture = nullptr;
    }

    if (m_renderQuad)
    {
        m_renderQuad->Shutdown();
        delete m_renderQuad;
        m_renderQuad = nullptr;
    }

    if (m_boxModel && m_boxModel != m_mainModel)
    {
        m_boxModel->Shutdown();
        delete m_boxModel;
    }
    m_boxModel = nullptr;

    if (m_capsuleModel)
    {
        m_capsuleModel->Shutdown();
        delete m_capsuleModel;
        m_capsuleModel = nullptr;
    }
    if (m_mainModel)
    {
        m_mainModel->Shutdown();
        delete m_mainModel;
        m_mainModel = nullptr;
    }

    if (m_debugVisualizer)
    {
        delete m_debugVisualizer;
        m_debugVisualizer = nullptr;
    }

    if (m_shadowShader)
    {
        m_shadowShader->Shutdown();
        delete m_shadowShader;
        m_shadowShader = nullptr;
    }

    if (m_shadowMap)
    {
        m_shadowMap->Shutdown();
        delete m_shadowMap;
        m_shadowMap = nullptr;
    }

    if (m_renderer)  // Проверка перед удалением
    {
      
        delete m_renderer;
        m_renderer = nullptr;  // Обязательно обнуляем!
    }

    m_colorShader = nullptr;

    m_editorUI.Shutdown();

    if (m_skySRV)
    {
        m_skySRV->Release();
        m_skySRV = nullptr;
    }

    if (m_wireframeRS)
    {
        m_wireframeRS->Release();
        m_wireframeRS = nullptr;
    }

    dwrite_text.Shutdown();

    if (m_direct3D)
        m_direct3D->Shutdown();

    m_input = nullptr;

}

void ApplicationClass::RemoveTestRifleVisuals()
{
    if (m_worldRifleVisual != INVALID_ENTITY)
        m_sceneManager.RemoveObject(m_worldRifleVisual);
    if (m_firstPersonRifleVisual != INVALID_ENTITY)
        m_sceneManager.RemoveObject(m_firstPersonRifleVisual);

    m_worldRifleVisual = INVALID_ENTITY;
    m_firstPersonRifleVisual = INVALID_ENTITY;
    m_firstPersonArms = INVALID_ENTITY;
}

void ApplicationClass::SetupTestRifleVisuals()
{
    RemoveTestRifleVisuals();

    const Entity player = m_gameplayController.GetPlayerEntity();
    if (player == INVALID_ENTITY || !m_direct3D)
        return;

    auto& registry = m_sceneManager.GetECSRegistry();
    const Entity weaponEntity = WeaponSystem::GetEquippedWeaponEntity(registry, player);
    FirstPersonViewComponent* armsView = nullptr;
    auto& viewModels = registry.GetComponents<FirstPersonViewComponent>();
    for (auto& [entity, viewModel] : viewModels)
    {
        if (viewModel.owner == player && viewModel.followCamera &&
            registry.HasComponent<MeshRendererComponent>(entity))
        {
            m_firstPersonArms = entity;
            armsView = &viewModel;
            break;
        }
    }
    auto* playCamera = registry.GetComponent<PlayCameraComponent>(player);
    if (m_activeWeaponView != INVALID_ENTITY &&
        m_activeWeaponView != weaponEntity)
    {
        auto& saved = m_weaponViewSnapshots[m_activeWeaponView];
        if (playCamera)
        {
            saved.camera = *playCamera;
            saved.hasCamera = true;
        }
        if (armsView)
        {
            saved.armsCameraOffset = armsView->cameraOffset;
            saved.armsRotationOffset = armsView->rotationOffset;
            saved.armsScale = armsView->scale;
            saved.lookUpLimit = armsView->lookUpLimit;
            saved.lookDownLimit = armsView->lookDownLimit;
            saved.hasArms = true;
        }
    }
    auto* weapon = registry.GetComponent<WeaponComponent>(weaponEntity);
    if (!weapon)
    {
        m_activeWeaponView = INVALID_ENTITY;
        return;
    }

    // A preset belongs to the weapon entity. Load it on first equip, then
    // keep live Play-mode edits when visuals are rebuilt or slots change.
    const bool firstLoad = m_loadedWeaponProfiles.insert(weaponEntity).second;
    FoyeGrip::Profile sourceGrip;
    const bool fromBlender = firstLoad && FoyeGrip::Load(weapon->visualModelPath,sourceGrip,weapon);
    if (firstLoad && !fromBlender && !weapon->gripProfileName.empty())
        m_sceneManager.LoadWeaponProfile(*weapon);
    else if (m_activeWeaponView != weaponEntity)
    {
        const auto saved = m_weaponViewSnapshots.find(weaponEntity);
        if (saved != m_weaponViewSnapshots.end())
        {
            if (playCamera && saved->second.hasCamera)
                *playCamera = saved->second.camera;
            if (armsView && saved->second.hasArms)
            {
                armsView->cameraOffset = saved->second.armsCameraOffset;
                armsView->rotationOffset = saved->second.armsRotationOffset;
                armsView->scale = saved->second.armsScale;
                armsView->lookUpLimit = saved->second.lookUpLimit;
                armsView->lookDownLimit = saved->second.lookDownLimit;
            }
        }
    }
    if (firstLoad && !fromBlender && weapon->gripProfileName.empty()) FoyeGrip::ApplyWeapon(m_sceneManager,*weapon);
    m_activeWeaponView = weaponEntity;

    if (auto* animation = registry.GetComponent<AnimationComponent>(player))
    {
        for (auto& binding : animation->animations)
        {
            const std::string* clip = nullptr;
            if (binding.state == AnimationState::RifleIdle)
                clip = &weapon->rifleIdleAnimation;
            if (binding.state == AnimationState::RifleGun)
                clip = &weapon->rifleGunAnimation;
            if (clip && binding.name != *clip)
            {
                binding.name = *clip;
                binding.index = -1;
            }
        }
    }

    AssimpModelClass* rifleModel = m_sceneManager.GetOrCreateModel(
        weapon->visualModelPath,
        m_direct3D->GetDevice(),
        m_direct3D->GetDeviceContext(),
        "",
        false);
    if (!rifleModel)
        return;

    if (weapon->showWorldVisual)
    {
        SpawnObjectDesc worldDesc;
        worldDesc.model = rifleModel;
        worldDesc.name = "Weapon Visual (World)";
        worldDesc.meshCastsShadow = true;
        m_worldRifleVisual = m_sceneManager.SpawnObject(std::move(worldDesc));

        BoneAttachmentComponent worldAttachment;
        worldAttachment.parent = player;
        worldAttachment.boneName = weapon->rightHandBone;
        worldAttachment.localPosition = WeaponIKSystem::AttachmentPosition(weapon->worldGrip);
        worldAttachment.localRotation = weapon->worldGrip.rotation;
        worldAttachment.localScale = weapon->worldGrip.scale;
        registry.AddComponent<BoneAttachmentComponent>(m_worldRifleVisual, worldAttachment);
        registry.AddComponent<WeaponOwnerComponent>(
            m_worldRifleVisual, WeaponOwnerComponent{ player });
    }

    if (m_firstPersonArms == INVALID_ENTITY || !weapon->showFirstPersonVisual)
        return;

    SpawnObjectDesc fpDesc;
    fpDesc.model = rifleModel;
    fpDesc.name = "Weapon Visual (First Person)";
    fpDesc.meshCastsShadow = false;
    m_firstPersonRifleVisual = m_sceneManager.SpawnObject(std::move(fpDesc));

    FirstPersonViewComponent fpVisual;
    fpVisual.owner = player;
    fpVisual.followCamera = false;
    fpVisual.syncAnimation = false;
    fpVisual.hideOwner = false;
    registry.AddComponent<FirstPersonViewComponent>(m_firstPersonRifleVisual, fpVisual);

    BoneAttachmentComponent fpAttachment;
    fpAttachment.parent = m_firstPersonArms;
    fpAttachment.boneName = weapon->rightHandBone;
    fpAttachment.localPosition = WeaponIKSystem::AttachmentPosition(weapon->firstPersonGrip);
    fpAttachment.localRotation = weapon->firstPersonGrip.rotation;
    fpAttachment.localScale = weapon->firstPersonGrip.scale;
    registry.AddComponent<BoneAttachmentComponent>(m_firstPersonRifleVisual, fpAttachment);
    registry.AddComponent<WeaponOwnerComponent>(
        m_firstPersonRifleVisual, WeaponOwnerComponent{ player });
}

void ApplicationClass::UpdateTestRifleVisuals()
{
    const Entity player = m_gameplayController.GetPlayerEntity();
    if (player == INVALID_ENTITY)
        return;

    auto& registry = m_sceneManager.GetECSRegistry();
    const Entity weaponEntity = WeaponSystem::GetEquippedWeaponEntity(registry, player);
    auto* weapon = registry.GetComponent<WeaponComponent>(weaponEntity);
    if (!weapon)
        return;

    auto applyGrip = [&](Entity visual, const WeaponGripTransform& grip)
    {
        if (visual == INVALID_ENTITY)
            return;
        if (auto* attachment = registry.GetComponent<BoneAttachmentComponent>(visual))
        {
            attachment->boneName = weapon->rightHandBone;
            attachment->localPosition = WeaponIKSystem::AttachmentPosition(grip);
            attachment->localRotation = grip.rotation;
            attachment->localScale = grip.scale;
        }
    };

    applyGrip(m_worldRifleVisual, weapon->worldGrip);
    applyGrip(m_firstPersonRifleVisual, weapon->firstPersonGrip);

    if (auto* armsView =
        registry.GetComponent<FirstPersonViewComponent>(m_firstPersonArms))
    {
        armsView->pitchScale = weapon->firstPersonPitchScale;
        armsView->pitchOffset = weapon->firstPersonPitchOffset;
    }
}

void ApplicationClass::UpdateNpcWeaponVisuals()
{
    if (!m_direct3D) return;
    auto& registry = m_sceneManager.GetECSRegistry();
    // Сначала чистим снятое/заменённое оружие. Не меняем ECS во время обхода его пула.
    std::vector<Entity> remove;
    std::unordered_map<Entity, Entity> visuals;
    registry.ForEach<NpcWeaponVisualComponent>([&](Entity visual, NpcWeaponVisualComponent& link) {
        const Entity equipped = WeaponSystem::GetEquippedWeaponEntity(registry, link.owner);
        const auto* weapon = registry.GetComponent<WeaponComponent>(equipped);
        if (!registry.HasComponent<NPCComponent>(link.owner) || !weapon ||
            !registry.HasComponent<ActiveComponent>(link.owner) || !weapon->showWorldVisual ||
            equipped != link.weapon || weapon->visualModelPath != link.modelPath)
            remove.push_back(visual);
        else visuals[link.owner] = visual;
    });
    for (Entity visual : remove) m_sceneManager.RemoveObject(visual);

    std::vector<Entity> owners;
    registry.ForEach<NPCComponent>([&](Entity npc, NPCComponent&) { owners.push_back(npc); });
    for (Entity npc : owners)
    {
        if (registry.HasComponent<PlayerGameTag>(npc) ||
            !registry.HasComponent<ActiveComponent>(npc)) continue;
        if (registry.HasComponent<InventoryComponent>(npc))
            InventorySystem::EnsureInventory(registry, npc);
        const Entity equipped = WeaponSystem::GetEquippedWeaponEntity(registry, npc);
        auto* weapon = registry.GetComponent<WeaponComponent>(equipped);
        if (!weapon) continue;
        // Как у игрока: профиль читается только при первой экипировке,
        // последующие кадры не затирают ручные изменения Animation Studio.
        if (m_loadedWeaponProfiles.insert(equipped).second)
        {
            if (!weapon->gripProfileName.empty()) m_sceneManager.LoadWeaponProfile(*weapon);
            FoyeGrip::ApplyWeapon(m_sceneManager,*weapon);
        }
        if (!weapon->showWorldVisual || weapon->visualModelPath.empty()) continue;
        Entity visual = visuals.count(npc) ? visuals.at(npc) : INVALID_ENTITY;
        if (visual == INVALID_ENTITY)
        {
            auto* model = m_sceneManager.GetOrCreateModel(weapon->visualModelPath,
                m_direct3D->GetDevice(), m_direct3D->GetDeviceContext(), "", false);
            if (!model) continue;
            SpawnObjectDesc desc;
            desc.model = model;
            desc.name = "Weapon Visual (NPC)";
            desc.meshCastsShadow = true;
            visual = m_sceneManager.SpawnObject(std::move(desc));
            registry.AddComponent<NpcWeaponVisualComponent>(visual,
                NpcWeaponVisualComponent{ npc, equipped, weapon->visualModelPath });
            registry.AddComponent<WeaponOwnerComponent>(visual, WeaponOwnerComponent{ npc });
            registry.AddComponent<EditorSelectionComponent>(visual, EditorSelectionComponent{ true, npc });
            registry.AddComponent<BoneAttachmentComponent>(visual, BoneAttachmentComponent{});
        }
        // Те же worldGrip, pivot и сокет, которые редактирует Animation Studio.
        auto* attachment = registry.GetComponent<BoneAttachmentComponent>(visual);
        attachment->parent = npc;
        attachment->boneName = weapon->rightHandBone;
        attachment->localPosition = WeaponIKSystem::AttachmentPosition(weapon->worldGrip);
        attachment->localRotation = weapon->worldGrip.rotation;
        attachment->localScale = weapon->worldGrip.scale;
    }
}

bool ApplicationClass::Frame(float dt)
{
    if (m_battleOptions) dt = BeginBattleQaTick();
    auto battleStageStart = std::chrono::steady_clock::now();
    const auto finishBattleStage = [&](double& total, double& current)
    {
        if (!m_battleOptions) return;
        const auto now = std::chrono::steady_clock::now();
        current = std::chrono::duration<double, std::milli>(
            now - battleStageStart).count();
        total += current;
        battleStageStart = now;
    };
    const auto measureBattleCall = [&](double& current, auto&& call)
    {
        if (!m_battleOptions) { call(); return; }
        const auto start = std::chrono::steady_clock::now();
        call();
        current += std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
    };
    if (m_weaponDemo) UpdateWeaponQAInput();
    if (m_weaponQA) dt = 1.0f / 60.0f;
    // DebugHud uses unscaled frame time, so a temporary message also disappears
    // while gameplay simulation is paused.
    DebugHud::Get().Update(dt);
    // =====================================================
    // 0. Input
    // =====================================================
    m_inputManager.Update(m_input);
    m_events.Clear();

    
    // =====================================================
    // 1. Engine mode toggle: F5 = Editor / Play
    // =====================================================
    const bool f5Down = m_input && m_input->IsKeyDown(VK_F5);
    const bool f1Down = m_input && m_input->IsKeyDown(VK_F1);
    const bool f2Down = m_input && m_input->IsKeyDown(VK_F2);
    const bool f6Down = m_input && m_input->IsKeyDown(VK_F6);

    if (f1Down && !m_wasF1Down)
    {
        m_editorUI.ToggleObjectDebugWindow();
    }
    m_wasF1Down = f1Down;

    if (f6Down && !m_wasF6Down)
    {
        if (m_camera && m_direct3D)
        {
            m_camera->Render();
            XMMATRIX cutView;
            XMMATRIX cutProjection;
            m_camera->GetViewMatrix(cutView);
            m_direct3D->GetProjectionMatrix(cutProjection);

            CameraClass::Ray cutRay = m_camera->CreatePickingRay(
                m_inputManager.GetMouseX(),
                m_inputManager.GetMouseY(),
                m_screenWidth,
                m_screenHeight,
                cutView,
                cutProjection);

            MeshCuttingTest::CutByRayAsync(
                m_sceneManager.GetECSRegistry(),
                m_direct3D->GetDevice(),
                m_jobSystem,
                cutRay);
        }
    }
    m_wasF6Down = f6Down;

   // The arena menu queues this for the next frame, after scene loading. It
   // goes through the same player, camera and simulation setup as F5.
   const bool startArenaPlay = std::exchange(m_startArenaPlay, false);
   if ((f5Down && !m_wasF5Down) || startArenaPlay)
{
    if (m_engineMode == EngineMode::Editor)
    {
        if (m_gameplayController.EnterPlayMode(m_sceneManager.GetECSRegistry()))
        {
            // Интерактивный F5 начинает новый бой из текущих позиций редактора.
            // Battle QA заранее задаёт наблюдение и seed, поэтому его состояние
            // здесь сохраняем ради воспроизводимых сценарных проверок.
            if (!m_battleOptions)
                NpcPlaySessionReset::Run(m_sceneManager.GetECSRegistry());
            m_engineMode = EngineMode::Play;
            timer.Reset();
            m_worldEventLog.Clear();
            m_triggerZoneSystem.Reset();
            m_interactionSystem.CloseOpenedEntity();
            if (!m_battleOptions)
                m_cameraController.EnterPlayMode();
            auto& registry = m_sceneManager.GetECSRegistry();
            const Entity player = m_gameplayController.GetPlayerEntity();
            m_loadedWeaponProfiles.clear();
            m_weaponViewSnapshots.clear();
            m_activeWeaponView = INVALID_ENTITY;
            // An AI-only training scene has no local player.  Do not create a
            // phantom inventory/weapon for INVALID_ENTITY in observer mode.
            if (player != INVALID_ENTITY)
            {
                InventorySystem::EnsureInventory(registry, player);
                SetupTestRifleVisuals();
            }
        }
    }
    else
    {
        // AI/controller systems do not run in Editor mode, but PhysicsSystem
        // continues stepping the world. Without explicitly clearing the last
        // Play-frame intent, btKinematicCharacterController keeps applying the
        // cached displacement forever (and can appear to reverse if the final
        // portal frame happened to contain the opposite alignment command).
        auto& registry = m_sceneManager.GetECSRegistry();
        registry.ForEach<CharacterMovement>(
            [&](Entity, CharacterMovement& movement)
            {
                movement.walkDirection = { 0.0f, 0.0f, 0.0f };
                movement.currentSpeed = 0.0f;
                movement.isMoving = false;
                movement.wantsRun = false;
                movement.isRunning = false;
                movement.wantJump = false;
                movement.locomotionState = PlayerLocomotionState::Idle;
            });
        registry.ForEach<CharacterController>(
            [&](Entity, CharacterController& controller)
            {
                if (controller.controller)
                {
                    controller.controller->setWalkDirection(
                        btVector3(0.0f, 0.0f, 0.0f));
                    controller.controller->setVelocityForTimeInterval(
                        btVector3(0.0f, 0.0f, 0.0f), btScalar(0.0f));
                }
            });
        RagdollSystem::Update(registry, false);
        m_editorUI.CloseSocketStudio(m_sceneManager);
        NpcCombatDebugCommandSystem::ClearAll(
            m_sceneManager.GetECSRegistry());
        NpcSimulationStudio::ClearHistory();
        FoyeGrip::Sync(m_sceneManager,false);
        RemoveTestRifleVisuals();
        m_triggerZoneSystem.Reset();
        m_interactionSystem.CloseOpenedEntity();
        m_engineMode = EngineMode::Editor;
        m_cameraController.ExitPlayMode();
    }
}

    m_wasF5Down = f5Down;

    const bool isEditorMode = m_engineMode == EngineMode::Editor;
    const bool isPlayMode = m_engineMode == EngineMode::Play;
    // Камера наблюдателя независима от настоящей игровой мишени.
    static bool wasLogicStudio = false;
    static bool wasObserverFreeFly = false;
    static auto previousLogicView = CameraController::PlayViewMode::ThirdPerson;
    if (!isPlayMode) NpcSimulationStudio::enabled = false;
    const bool logicStudio = isPlayMode && NpcSimulationStudio::enabled;
    const bool animationStudio = isPlayMode && !logicStudio &&
        m_editorUI.IsAnimationStudioOpen();
    const Entity animationStudioTarget = animationStudio
        ? m_editorUI.GetAnimationStudioTarget() : INVALID_ENTITY;
    if (logicStudio != wasLogicStudio)
    {
        if (logicStudio)
        {
            previousLogicView = m_cameraController.GetPlayViewMode();
            m_cameraController.SetPlayViewMode(CameraController::PlayViewMode::ThirdPerson);
        }
        else m_cameraController.SetPlayViewMode(previousLogicView);
        m_playUiCursorActive = true;
        m_cameraController.ReleaseMouseCapture();
        wasLogicStudio = logicStudio;
    }
    const bool playerFallen = m_sceneManager.GetECSRegistry().HasComponent<FallenCharacter>(
        m_gameplayController.GetPlayerEntity());
    const bool observerFreeFly = isPlayMode &&
        (logicStudio || playerFallen || m_gameplayController.GetPlayerEntity() == INVALID_ENTITY);
    if (observerFreeFly)
    {
        // Studio windows may close another preview mode during their render.
        // Reassert observer free-fly every frame so an AI-only scene cannot
        // silently fall back to a missing player camera.
        m_cameraController.SetSocketStudioFreeFly(true);
    }
    if (observerFreeFly != wasObserverFreeFly)
    {
        if (!observerFreeFly)
            m_cameraController.SetSocketStudioFreeFly(false);
        m_playUiCursorActive = observerFreeFly;
        m_cameraController.ReleaseMouseCapture();
        wasObserverFreeFly = observerFreeFly;
    }
    bool weaponCrosshairValid = false;
    float weaponCrosshairX = 0.0f;
    float weaponCrosshairY = 0.0f;
    float simulationDeltaTime = dt;
    bool simulationRunning = isPlayMode;

    // In observer/NPC Studio mode ImGui owns the mouse only while it actually
    // needs it.  Outside UI the same visible cursor can start RMB free-look,
    // so no F2 round-trip is needed. WantCaptureMouse is from the previous
    // completed ImGui frame, which is the intended way to route this frame.
    if (observerFreeFly)
    {
        // While RMB free-look is captured, Windows keeps the physical cursor
        // in the screen centre. That artificial centre must not be mistaken
        // for hovering a Studio window and cancel the camera drag.
        const bool cameraOwnsMouse =
            m_inputManager.IsMouseCaptured(m_input);
        m_playUiCursorActive =
            !cameraOwnsMouse && m_editorUI.WantCaptureMouse();
        if (m_playUiCursorActive)
            m_cameraController.ReleaseMouseCapture();
    }
    // Normal player mode keeps the old explicit F2 switch because its camera
    // is continuously captured for gameplay aiming.
    else if (isPlayMode && f2Down && !m_wasF2Down)
    {
        m_playUiCursorActive = !m_playUiCursorActive;
        if (m_playUiCursorActive)
            m_cameraController.ReleaseMouseCapture();
    }
    else if (!isPlayMode)
    {
        m_playUiCursorActive = false;
    }
    m_wasF2Down = f2Down;

    const bool playerControlAvailable = isPlayMode && !logicStudio && !playerFallen &&
        !m_cameraController.IsSocketStudioFreeFly();
    auto& inventoryPanel = m_gameHud.inventoryPanel;
    auto& inventoryRegistry = m_sceneManager.GetECSRegistry();
    const Entity inventoryPlayer = m_gameplayController.GetPlayerEntity();
    const bool inventoryKey = m_input && m_input->IsKeyDown('I');
    const bool canBrowse = playerControlAvailable && !observerFreeFly &&
        !animationStudio && !m_playUiCursorActive && m_input &&
        m_interactionSystem.GetOpenedEntity() == INVALID_ENTITY &&
        GetForegroundWindow() == m_hwnd;
    const bool wasBrowsing = inventoryPanel.open;
    if (!canBrowse || (inventoryPanel.open && m_input->IsKeyDown(VK_ESCAPE)))
        inventoryPanel.open = false;
    else if (inventoryKey && !m_inventoryKeyDown)
    {
        if (inventoryPanel.open) inventoryPanel.open = false;
        else if (const auto* pack = InventorySystem::EnsureInventory(inventoryRegistry, inventoryPlayer))
        {
            inventoryPanel.Show(*pack, inventoryRegistry.Context<ContainerRegistry>());
            m_cameraController.ReleaseMouseCapture();
        }
    }
    m_inventoryKeyDown = inventoryKey;
    InventoryHud::Action inventoryAction{};
    if (inventoryPanel.open)
    {
        // Use the ordinary pickup event. Never expose a pickup across a wall.
        inventoryPanel.nearby.clear();
        if (const auto* actor = inventoryRegistry.GetComponent<TransformComponent>(inventoryPlayer))
        {
            const auto* ctrl = inventoryRegistry.GetComponent<CharacterController>(inventoryPlayer);
            auto origin = actor->position;
            origin.y += 1.f;
            for (auto& [id,interaction] : inventoryRegistry.GetComponents<InteractionComponent>())
            {
                if (!interaction.enabled || !inventoryRegistry.HasComponent<ActiveComponent>(id)) continue;
                const auto* item = inventoryRegistry.GetComponent<ItemPickupComponent>(id);
                const auto* gun = inventoryRegistry.GetComponent<WeaponPickupComponent>(id);
                if (!item && (!gun || !gun->enabled)) continue;
                const auto* tr = inventoryRegistry.GetComponent<TransformComponent>(id);
                if (!tr) continue;
                const auto& p = tr->position;
                DirectX::XMFLOAT3 dir{p.x-origin.x,p.y-origin.y,p.z-origin.z};
                const float distance = std::sqrt(dir.x*dir.x+dir.y*dir.y+dir.z*dir.z);
                if (distance > (std::min)(interaction.maxDistance,3.f)) continue;
                PhysicsRaycastHit hit;
                if (PhysicsRaycast::CastRay(origin,dir,PhysicsWorld::Get().GetWorld(),distance,
                    inventoryPlayer,ctrl?ctrl->ghostObj:nullptr,hit) && hit.entity!=id) continue;
                InventoryCell cell;
                if (item) cell.value=item->itemID;
                else cell.value=id;
                inventoryPanel.nearby.push_back({id,cell,distance});
            }
            std::sort(inventoryPanel.nearby.begin(),inventoryPanel.nearby.end(),
                [](const auto& a,const auto& b){return a.distance==b.distance?a.entity<b.entity:a.distance<b.distance;});
        }
        inventoryAction = inventoryPanel.Update(inventoryRegistry, inventoryPlayer, m_hwnd,
            float(m_screenWidth), float(m_screenHeight), m_input->IsLeftButtonDown(),
            m_input->IsRightButtonDown(), {m_input->IsKeyDown('1'), m_input->IsKeyDown('2'),
            m_input->IsKeyDown('3')}, !timer.IsPaused());
    }
    if (wasBrowsing && !inventoryPanel.open) m_inventoryReleasePending = true;
    const bool inventoryCapturesInput = inventoryPanel.open || m_inventoryReleasePending;
    if (!isPlayMode || (m_input && !m_input->IsLeftButtonDown() && !m_input->IsRightButtonDown() &&
        !m_input->IsKeyDown('1') && !m_input->IsKeyDown('2') && !m_input->IsKeyDown('3') &&
        !m_input->IsKeyDown(VK_ESCAPE) && !m_input->IsKeyDown('G')))
        m_inventoryReleasePending = false;
    const bool locomotionEnabled = playerControlAvailable && !inventoryCapturesInput &&
        (!m_playUiCursorActive || !m_editorUI.WantTextInput());
    m_gameplayInputSystem.Sample(
        m_input,
        isPlayMode,
        playerControlAvailable && !m_playUiCursorActive && !inventoryCapturesInput,
        locomotionEnabled);
    const GameInputFrame& gameInput = m_gameplayInputSystem.GetFrame();

    if (isPlayMode && m_inputManager.WasKeyPressed('J'))
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity player = m_gameplayController.GetPlayerEntity();

        if (player != INVALID_ENTITY)
            FallenCharacter::Begin(registry, player);
    }

    if (isPlayMode && playerFallen &&
        gameInput.Pressed(GameAction::Test))
    {
        RagdollSystem::Recover(
            m_sceneManager.GetECSRegistry(),
            m_gameplayController.GetPlayerEntity()
        );
    }

    if (isPlayMode)
        m_gameplayInputSystem.UpdateSession(
            m_cameraController, timer);

  
    measureBattleCall(m_battleCurrentTiming.assetJobsMs, [&] {
        m_jobSystem.ExecuteMainThreadJobs();
        m_assetLoadSystem.Update(m_direct3D->GetDevice());
        m_sceneManager.UpdateAsyncShipImport(
            m_direct3D->GetDevice(),
            m_direct3D->GetDeviceContext(), 4.0f);
    });

    if (m_physicsDebugRenderer)
    {
        m_physicsDebugRenderer->UpdateInteractionRays(dt);
    }

    // =====================================================
    // 2. Editor input / camera
    // =====================================================
    bool imguiWantsMouse = false;

    // Обновляем отладочные переключатели и в редакторе, и в режиме игры.
    // Ниже режим игры сам отключит лишние категории, но оставит лучи оружия.
    m_physicsDebugSettings = m_editorUI.GetPhysicsDebugSettings();

    if (isEditorMode)
    {
        imguiWantsMouse =
            m_editorUI.WantCaptureMouse()
            || ImGuizmo::IsOver()
            || ImGuizmo::IsUsing();

        m_cameraController.UpdateModeToggle(imguiWantsMouse);

        if (m_cameraController.IsFreeMode())
        {
            m_cameraController.UpdateFree(dt, imguiWantsMouse);
        }
        else if (imguiWantsMouse)
        {
            m_cameraController.ReleaseMouseCapture();
        }
    
    }

    if (m_engineMode == EngineMode::Play)
    {
        if (logicStudio)
        {
            // Пауза останавливает и мировые часы, не только движение/AI.
            const bool oldPause = timer.IsPaused();
            const float oldScale = timer.GetTimeScale();
            timer.SetPaused(NpcSimulationStudio::paused && !NpcSimulationStudio::step);
            timer.SetTimeScale(NpcSimulationStudio::step ? 1.0f : NpcSimulationStudio::speed);
            simulationDeltaTime = timer.Update(NpcSimulationStudio::step ? 1.0f/60.0f : dt);
            timer.SetTimeScale(oldScale);
            timer.SetPaused(oldPause);
        }
        else if (animationStudio)
        {
            // Animation Studio owns a separate preview clock. Freeze the whole
            // gameplay tick, including NPC decisions, Bullet and combat timers.
            const bool oldPause = timer.IsPaused();
            timer.SetPaused(true);
            simulationDeltaTime = timer.Update(dt);
            timer.SetPaused(oldPause);
        }
        else simulationDeltaTime = timer.Update(dt);
        if (logicStudio)
        {
            // Один шаг запускает ту же цепочку AI/физики, что и обычная игра.
            NpcSimulationStudio::step = false;
            if (NpcSimulationStudio::moveTarget)
            {
                auto& simRegistry = m_sceneManager.GetECSRegistry();
                const Entity simPlayer = m_gameplayController.GetPlayerEntity();
                MoveDebugCharacter(simRegistry, simPlayer, NpcSimulationStudio::targetPosition);
                NpcSimulationStudio::moveTarget = false;
            }

            NpcDebugDamageRequest debugDamage;
            if (NpcSimulationStudio::ConsumeDamageRequest(debugDamage))
            {
                auto& simRegistry = m_sceneManager.GetECSRegistry();
                if (debugDamage.nearMiss)
                {
                    // Near miss не изображает физическое попадание: это отдельный
                    // отладочный сигнал угрозы без изменения здоровья NPC.
                    if (auto* tactical = simRegistry.GetComponent<NpcTacticalComponent>(debugDamage.target))
                    {
                        tactical->underFireTime = 3.0f;
                        // Near miss передаёт угрозу, но не должен считаться
                        // реальным попаданием при выборе штурмовой тактики.
                        if (tactical->damageReactionCooldown <= 0.0f)
                        {
                            tactical->damageReactionWasHit = false;
                            tactical->damageReactionPending = true;
                        }
                        NpcSimulationStudio::PushEvent(timer.GetTotalSeconds(), debugDamage.target,
                            NpcDebugEventCategory::Damage, "Симуляция близкого выстрела",
                            "Здоровье не изменено; передан только сигнал угрозы",
                            "Near miss simulated",
                            "Health was not changed; only the threat signal was sent");
                    }
                }
                else
                {
                    // Настоящий debug-hit идёт через ту же очередь DamageSystem,
                    // что и оружие: реакции, здоровье и смерть не дублируются UI.
                    DamageEvent event;
                    event.target = debugDamage.target;
                    event.source = debugDamage.source;
                    event.damageAmount = debugDamage.amount;
                    event.damageType = debugDamage.type;
                    event.bodyPart = debugDamage.bodyPart;
                    if (const auto* transform = simRegistry.GetComponent<TransformComponent>(debugDamage.target))
                        event.hit_position = transform->position;
                    event.hit_normal = { 0.0f, 1.0f, 0.0f };
                    m_damageSystem.AddDamageEvent(event);
                    NpcSimulationStudio::PushEvent(timer.GetTotalSeconds(), debugDamage.target,
                        NpcDebugEventCategory::Debug, "Отладочное попадание поставлено в очередь",
                        "Событие передано штатному DamageSystem",
                        "Debug hit queued",
                        "The event was sent to the regular DamageSystem");
                }
            }
        }
        simulationRunning = simulationDeltaTime > 0.0f;
        if (logicStudio)
        {
            // Предварительный снимок сохраняет baseline даже на паузе. Благодаря
            // ему первое же тестовое попадание не теряется из истории здоровья.
            NpcSimulationStudio::Capture(
                m_sceneManager.GetECSRegistry(), timer.GetTotalSeconds());
        }

        m_interactionSystem.Update(
            m_camera.get(),
            gameInput,
            &m_sceneManager.GetECSRegistry(),
            PhysicsWorld::Get().GetWorld(),
            m_physicsDebugRenderer,
            m_physicsDebugSettings,
            m_events
        );

        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity player = m_gameplayController.GetPlayerEntity();

        // Удержание B перевязывает того союзника, на которого смотрит игрок;
        // без подходящей цели игрок перевязывает себя. Это общий код первой
        // помощи: он не лечит локальные травмы и требует близкой дистанции.
        if (simulationRunning && player != INVALID_ENTITY &&
            gameInput.Down(GameAction::FirstAid))
        {
            const Entity hovered = m_interactionSystem.GetHoveredEntity();
            const Entity patient = hovered != INVALID_ENTITY &&
                NeedsFirstAid(registry, hovered) &&
                IsTreatablePatient(registry, player, hovered) &&
                MedicalTreatment::IsInReach(registry, player, hovered)
                ? hovered : player;
            MedicalTreatment::ApplyFirstAid(
                registry, player, patient, simulationDeltaTime);
        }

        if (simulationRunning && inventoryPanel.open && player == inventoryPlayer &&
            inventoryAction.pickup != INVALID_ENTITY)
            m_events.Emit(InteractionEvent{player,inventoryAction.pickup});
        m_weaponPickupSystem.Update(
            registry, player, m_events, dt, simulationRunning,
            [this](Entity pickup) { m_sceneManager.RemoveObject(pickup); });

        if (simulationRunning && inventoryPanel.open && player == inventoryPlayer)
        {
            if (inventoryAction.pickup != INVALID_ENTITY)
                inventoryPanel.WorldResult(true,m_weaponPickupSystem.GetFeedback().success);
            if (inventoryAction.dropHeld)
            {
                const auto result = ItemDropSystem::DropFromHands(m_sceneManager,player);
                m_weaponPickupSystem.ReportItemDrop(result);
                inventoryPanel.WorldResult(false,bool(result));
            }
            if (inventoryAction.drop != INVALID_ENTITY && m_camera)
                m_weaponPickupSystem.DropActive(registry, player,
                    m_camera->GetPosition(), m_camera->GetForward(), inventoryAction.drop);
            if (m_weaponPickupSystem.ConsumeInventoryChanged() || inventoryAction.refresh)
                SetupTestRifleVisuals();
        }
        if (simulationRunning && !m_playUiCursorActive && !inventoryCapturesInput &&
            player != INVALID_ENTITY &&
            m_gameplayInputSystem.UpdateInventory(
                m_weaponPickupSystem, m_sceneManager, player,
                m_camera.get()))
            SetupTestRifleVisuals();

        if (simulationRunning)
        {
            m_doorSystem.ProcessEvents(registry, m_events);
            m_doorSystem.Update(registry, simulationDeltaTime);
        }
        // Input snapshot suppresses gameplay actions while runtime UI owns them.
        // Keep pumping completed asynchronous repairs even during UI interaction.
        if (simulationRunning)
        {
            m_repairSystem.Update(
                m_sceneManager.GetECSRegistry(),
                simulationDeltaTime,
                gameInput,
                m_camera.get(),
                PhysicsWorld::Get().GetWorld(),
                m_jobSystem, m_worldEventLog, timer.GetTotalSeconds());
        }
        UpdateTestRifleVisuals();
    }
    

    // Read the new mouse yaw before movement and armed-player facing use it.
    // Camera placement still happens after physics, at the final foot point.
    if (isPlayMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity player = m_gameplayController.GetPlayerEntity();
        if (const auto* playCamera =
            registry.GetComponent<PlayCameraComponent>(player))
        {
            m_cameraController.SetFirstPersonEyeRightOffset(
                playCamera->firstPersonEyeOffset.x);
            m_cameraController.SetFirstPersonEyeHeight(
                playCamera->firstPersonEyeOffset.y);
            m_cameraController.SetFirstPersonForwardOffset(
                playCamera->firstPersonEyeOffset.z);
            m_cameraController.SetThirdPersonTargetOffset(
                playCamera->thirdPersonTargetOffset);
            m_cameraController.SetThirdPersonDistance(
                playCamera->thirdPersonDistance);
        }
        if (m_cameraController.IsFirstPerson())
        {
            registry.ForEach<FirstPersonViewComponent>(
                [&](Entity, FirstPersonViewComponent& view)
                {
                    if (view.owner == player && view.followCamera)
                    {
                        m_cameraController.SetFirstPersonLookUpLimit(view.lookUpLimit);
                        m_cameraController.SetFirstPersonLookDownLimit(view.lookDownLimit);
                    }
                });
        }
        const Entity openedEntity = m_interactionSystem.GetOpenedEntity();
        const bool deviceUiOpen =
            registry.HasComponent<GeneratorComponent>(openedEntity) ||
            registry.HasComponent<OxygenGeneratorComponent>(openedEntity);
        m_cameraController.UpdateFollowLook(dt,
            deviceUiOpen || m_playUiCursorActive || inventoryCapturesInput || m_weaponQA);
    }

    // =====================================================
    // 3. Gameplay input -> controller intent
    // =====================================================
    if (isPlayMode && simulationRunning)
    {
        m_gameplayController.Update(
            m_sceneManager.GetECSRegistry(),
            simulationDeltaTime,
            gameInput,
            !locomotionEnabled,
            m_cameraController.GetFollowYaw()
        );



        // Общий оружейный таймер нужен и игроку, и NPC. Весь ход решения NPC
        // теперь читается последовательно в NpcLogicFlow.h.
        WeaponSystem::UpdateTimers(m_sceneManager.GetECSRegistry(), simulationDeltaTime);
        measureBattleCall(m_battleCurrentTiming.npcLogicMs, [&] {
            NpcLogicFlow::UpdateBeforeController(
                m_sceneManager.GetECSRegistry(), simulationDeltaTime,
                timer.GetTotalSeconds(), m_npcUtilitySystem, m_jobSystem,
                PhysicsWorld::Get().GetWorld(), m_physicsDebugRenderer,
                m_physicsDebugSettings);
        });

        // При прицеливании кулаком персонаж должен смотреть туда же, куда камера.
        // Иначе клип и IK работают на модели, повёрнутой боком после ходьбы.
        auto& aimRegistry = m_sceneManager.GetECSRegistry();
        const Entity aimingPlayer = m_gameplayController.GetPlayerEntity();
        const auto* aimingAnimation =
            aimRegistry.GetComponent<AnimationComponent>(aimingPlayer);
        const auto* aimingPlayerData =
            aimRegistry.GetComponent<PlayerComponent>(aimingPlayer);
        const bool previewingPunch = aimingAnimation &&
            aimingAnimation->socketPreviewEnabled &&
            aimingAnimation->socketPreviewPunch &&
            !m_cameraController.IsSocketStudioEnabled() &&
            !m_cameraController.IsSocketStudioFreeFly();
        const bool facingCamera =
            WeaponSystem::GetEquippedWeaponEntity(aimRegistry, aimingPlayer) != INVALID_ENTITY ||
            gameInput.Down(GameAction::Aim) ||
            (aimingPlayerData && aimingPlayerData->punchActive) ||
            previewingPunch;
        if (facingCamera)
            if (auto* transform = aimRegistry.GetComponent<TransformComponent>(aimingPlayer))
                transform->rotation.y = DirectX::XMConvertToRadians(m_cameraController.GetFollowYaw()) + DirectX::XM_PI;

        // 7. Controller: применяет желаемое движение к Bullet capsule с коллизиями.
        measureBattleCall(m_battleCurrentTiming.controllerMs, [&] {
            CharacterControllerSystem::Update(
                m_sceneManager.GetECSRegistry(), simulationDeltaTime);
        });

        // 8. Animation: читает итоговые isMoving/isRunning/locomotionState и
        //    выбирает Idle, Walk или Run. Поэтому AI не запускает клипы напрямую.
        PlayerPunchSystem::Update(
            m_sceneManager.GetECSRegistry(), aimingPlayer, gameInput,
            m_camera.get(), PhysicsWorld::Get().GetWorld(),
            m_damageSystem, simulationDeltaTime);
        FoyeGrip::Sync(m_sceneManager,true);
        if (auto* prop = aimRegistry.GetComponent<CarryPose>(aimingPlayer))
            prop->raised = gameInput.Down(GameAction::Aim);
        measureBattleCall(m_battleCurrentTiming.animationControllerMs, [&] {
            AnimationController::Update(
                m_sceneManager.GetECSRegistry(), simulationDeltaTime);
        });
        m_damageSystem.Update(
            m_sceneManager.GetECSRegistry(), m_particleSystem,
            m_worldEventLog, timer.GetTotalSeconds(), simulationDeltaTime);
        if (logicStudio)
        {
            // Снимок делается после AI и урона, чтобы журнал показывал итог
            // реального тика, не влияя на порядок работы игровых систем.
            NpcSimulationStudio::Capture(
                m_sceneManager.GetECSRegistry(), timer.GetTotalSeconds());
        }
        m_particleSystem.Update(simulationDeltaTime, m_physicsDebugRenderer);
       
    }
    else if (animationStudio && animationStudioTarget != INVALID_ENTITY)
    {
        // The selected pose still needs its clip selection refreshed while
        // gameplay is paused. No other character receives an animation tick.
        AnimationController::Update(m_sceneManager.GetECSRegistry(),
            dt, animationStudioTarget);
    }

    // =====================================================
    // 4. World systems / physics
    // =====================================================
    finishBattleStage(m_battleBeforePhysicsMs,
        m_battleCurrentTiming.beforePhysicsMs);
    SyncCompartmentPositions();
    // Authoring mode must be stable: rigid bodies, flooding and pressure are
    // previewed only during Play. Water UV animation is visual-only and may
    // continue so the editor viewport does not look frozen.
    UpdatePhysics(isPlayMode ? simulationDeltaTime : 0.0f);
    UpdateWaterAnimation(isPlayMode ? simulationDeltaTime : dt);
    finishBattleStage(m_battlePhysicsMs,
        m_battleCurrentTiming.physicsMs);

    if (isPlayMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        if (simulationRunning)
            m_triggerZoneSystem.Update(registry, simulationDeltaTime, m_events);
        m_triggerActionSystem.Update(
            registry, m_events, dt, simulationRunning);
    }

    // =====================================================
    // 5. Play camera follows post-physics transform
    // =====================================================
    if (isPlayMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();

        Entity player = INVALID_ENTITY;

        registry.ForEach<PlayerGameTag>(
            [&](Entity entity, PlayerGameTag& tag)
            {
                player = entity;
            });

        Entity cameraTarget = player;
        const Entity studioTarget = m_editorUI.GetAnimationStudioTarget();
        if (studioTarget != INVALID_ENTITY && registry.IsAlive(studioTarget) &&
            registry.HasComponent<TransformComponent>(studioTarget))
            cameraTarget = studioTarget;

        if (cameraTarget != INVALID_ENTITY)
        {
            auto* transform =
                registry.GetComponent<TransformComponent>(cameraTarget);

            if (transform)
            {
                m_cameraController.UpdateFollow(transform);
            }
        }
    }

    // =====================================================
    // 6. Scene update
    // =====================================================
    if (isPlayMode)
    {
        FirstPersonViewSystem::UpdateCameraAnchors(
            m_sceneManager.GetECSRegistry(),
            m_camera.get(),
            m_gameplayController.GetPlayerEntity());
    }
    // Scene systems can still refresh derived zero-delta state in the editor,
    // but must not consume fuel, move actors or change vitals there.
    if (m_weaponQA && std::wcsstr(GetCommandLineW(), L"--pose-review"))
    {
        auto& world = m_sceneManager.GetECSRegistry();
        const auto actor = m_gameplayController.GetPlayerEntity();
        auto* anim = world.GetComponent<AnimationComponent>(actor);
        const auto* mesh = world.GetComponent<MeshRendererComponent>(actor);
        if (anim && mesh && mesh->model)
        {
            constexpr const char* lower[] = {"Kevin_Aim_Rifle","Kevin_Walk_R_I",
                "Kevin_Limp_R","Kevin_Rifle_Run","Kevin_Idle_Gun_R_SoftSway",
                "Kevin_Limp_R","Kevin_Walk","Kevin_Limp_R",
                "Kevin_Crouch_Rifle_Idle","Kevin_Crouch_Rifle_To_Stand","Kevin_Walk","Kevin_Run"};
            constexpr const char* top[] = {"","","Kevin_Walk_R_I","","",
                "Kevin_Aim_Rifle","Kevin_Aim_Rifle","Kevin_Idle_Gun_R_SoftSway",
                "", "", "Kevin_Walk_R_I", "Kevin_Rifle_Run"};
            const int tick = m_weaponQAFrame % 24;
            const int slot = (m_weaponQAFrame / 24) % 12;
            const float phase = static_cast<float>(tick) / 24;
            int baseIndex = mesh->model->FindAnimationIndexByName(lower[slot]);
            int upperIndex = *top[slot] ? mesh->model->FindAnimationIndexByName(top[slot]) : -1;
            // Exercise the real bindings, including empty legacy scene slots.
            if (slot == 1 || slot == 3 || slot == 4)
            {
                auto* motion = world.GetComponent<CharacterMovement>(actor);
                auto* playerData = world.GetComponent<PlayerComponent>(actor);
                if (motion && playerData)
                {
                    anim->socketPreviewEnabled = false;
                    motion->locomotionState = slot == 3 ? PlayerLocomotionState::Run :
                        slot == 1 ? PlayerLocomotionState::Walk : PlayerLocomotionState::Idle;
                    motion->isMoving = slot != 4;
                    playerData->aimMode = PlayerComponent::AimMode::Hip;
                    AnimationController::Update(world, 0.0f, actor);
                    baseIndex = anim->animationIndex;
                    upperIndex = anim->upperBodyAnimationIndex;
                }
            }
            anim->socketPreviewEnabled = true;
            anim->socketPreviewPlaying = false;
            anim->socketPreviewClip = baseIndex;
            anim->socketPreviewUpperClip = upperIndex;
            anim->socketPreviewBlendEnabled = anim->socketPreviewUpperClip >= 0;
            const auto time = [&](int id) {
                const auto* clip = mesh->model->GetAnimation(id);
                return clip ? phase * AnimationController::GetClipDurationSeconds(*clip) : 0.0f;
            };
            anim->socketPreviewTime = time(anim->socketPreviewClip);
            anim->socketPreviewUpperTime = time(anim->socketPreviewUpperClip);
            anim->isPlaying = true;
            if (m_weaponQAFrame <= 2)
                world.ForEach<NPCComponent>([&](Entity npc, NPCComponent&) {
                    if (npc != actor && world.HasComponent<ActiveComponent>(npc))
                        world.RemoveComponent<ActiveComponent>(npc);
                });
            const bool fp = m_weaponQAFrame >= 288;
            m_cameraController.SetPlayViewMode(fp ? CameraController::PlayViewMode::FirstPerson :
                CameraController::PlayViewMode::ThirdPerson);
            m_cameraController.SetSocketStudioEnabled(!fp);
            m_cameraController.SetSocketStudioYaw(tick < 8 ? 115.f : tick < 16 ? 165.f : -105.f);
            m_cameraController.SetSocketStudioDistance(3.0f);
            if (auto* tr = world.GetComponent<TransformComponent>(actor))
                m_cameraController.UpdateFollow(tr);
        }
    }
    UpdateNpcWeaponVisuals();
    m_sceneManager.UpdateAll(
        isPlayMode ? simulationDeltaTime : 0.0f,
        m_gameplayController.GetPlayerEntity(),
        m_camera.get(), PhysicsWorld::Get().GetWorld(),
        animationStudioTarget, animationStudio ? dt : 0.0f);
    if (isPlayMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();

        RagdollSystem::Update(registry, true);

        RagdollSystem::UpdateRecovery(
            registry, simulationDeltaTime);
    }
    m_sceneManager.UpdateLights();
    finishBattleStage(m_battleSceneMs,
        m_battleCurrentTiming.sceneMs);

    m_camera->Render();
    m_camera->GetViewMatrix(m_viewMatrix);

    // Применяем настройку и в Play Mode, и в редакторе. Projection и frustum
    // culling используют одну матрицу, поэтому дальность у них не расходится.
    auto& renderRegistry = m_sceneManager.GetECSRegistry();
    bool renderDistanceApplied = false;
    renderRegistry.ForEach<PlayerGameTag>([&](Entity entity, PlayerGameTag&)
    {
        if (renderDistanceApplied)
            return;
        if (auto* playCamera =
            renderRegistry.GetComponent<PlayCameraComponent>(entity))
        {
            playCamera->renderDistance =
                m_direct3D->SetRenderDistance(playCamera->renderDistance);
            renderDistanceApplied = true;
        }
    });
    m_direct3D->GetProjectionMatrix(m_projMatrix);

    // Камера выбирает точку прицеливания, но настоящий луч начинается у Muzzle.
    // Так прицел остаётся удобным, а близкая стена может перекрыть ствол.
    CameraClass::Ray weaponShotRay{};
    bool weaponShotRayValid = false;
    if (isPlayMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity player = m_gameplayController.GetPlayerEntity();
        const Entity weaponEntity = WeaponSystem::GetEquippedWeaponEntity(
            registry, player);
        const auto* weapon = registry.GetComponent<WeaponComponent>(weaponEntity);
        const bool firstPerson = m_cameraController.IsFirstPerson();
        const Entity rifleVisual = firstPerson
            ? m_firstPersonRifleVisual
            : m_worldRifleVisual;
        const auto* rifleTransform = rifleVisual != INVALID_ENTITY
            ? registry.GetComponent<TransformComponent>(rifleVisual)
            : nullptr;
        if (weapon && rifleVisual != INVALID_ENTITY && rifleTransform)
        {
            using namespace DirectX;
            const XMMATRIX rifleWorld = rifleTransform->GetWorldMatrix();
            const XMVECTOR muzzle = XMVector3TransformCoord(
                XMLoadFloat3(&weapon->muzzlePosition), rifleWorld);

            const XMFLOAT3 cameraOrigin = m_camera->GetPosition();
            const XMFLOAT3 cameraForward = m_camera->GetForward();
            PhysicsRaycastHit cameraAimHit;
            const auto* controller = registry.GetComponent<CharacterController>(player);
            const btCollisionObject* playerBody = controller
                ? controller->ghostObj : nullptr;
            PhysicsRaycast::CastRay(
                cameraOrigin,
                cameraForward,
                PhysicsWorld::Get().GetWorld(),
                weapon->range,
                player,
                playerBody,
                cameraAimHit);

            // Если камера ни во что не смотрит, сводим лучи на максимальной
            // дистанции. На обычной дистанции отклонение получается почти нулевым.
            const XMVECTOR aimPoint = cameraAimHit.collisionObject
                ? XMLoadFloat3(&cameraAimHit.position)
                : XMVectorAdd(
                    XMLoadFloat3(&cameraOrigin),
                    XMVectorScale(XMLoadFloat3(&cameraForward), weapon->range));
            const XMVECTOR toAim = XMVectorSubtract(aimPoint, muzzle);
            const float distanceSquared = XMVectorGetX(XMVector3LengthSq(toAim));

            XMFLOAT3 muzzlePoint{};
            XMStoreFloat3(&muzzlePoint, muzzle);
            if (std::isfinite(distanceSquared) && distanceSquared > 0.000001f)
            {
                const XMVECTOR direction = XMVector3Normalize(toAim);
                XMFLOAT3 shotDirection{};
                XMStoreFloat3(&shotDirection, direction);
                weaponShotRay = { muzzlePoint, shotDirection };
                weaponShotRayValid = true;

                // В первом лице прицел показывает реальную точку, куда упрётся
                // луч от дула, включая препятствие прямо перед оружием.
                if (firstPerson)
                {
                    PhysicsRaycastHit shotPreviewHit;
                    PhysicsRaycast::CastRay(
                        muzzlePoint,
                        shotDirection,
                        PhysicsWorld::Get().GetWorld(),
                        weapon->range,
                        player,
                        playerBody,
                        shotPreviewHit);
                    const XMVECTOR visibleAimPoint = shotPreviewHit.collisionObject
                        ? XMLoadFloat3(&shotPreviewHit.position)
                        : XMVectorAdd(
                            muzzle,
                            XMVectorScale(direction,
                                (std::min)(weapon->range, 40.0f)));
                    const XMVECTOR clip = XMVector3Transform(
                        visibleAimPoint,
                        m_viewMatrix * m_projMatrix);
                    const float w = XMVectorGetW(clip);
                    if (w > 0.0001f)
                    {
                        const float x = XMVectorGetX(clip) / w;
                        const float y = XMVectorGetY(clip) / w;
                        const float z = XMVectorGetZ(clip) / w;
                        if (std::isfinite(x) && std::isfinite(y) &&
                            z >= 0.0f && z <= 1.0f &&
                            std::abs(x) <= 0.96f && std::abs(y) <= 0.96f)
                        {
                            weaponCrosshairValid = true;
                            weaponCrosshairX = (x * 0.5f + 0.5f) * m_screenWidth;
                            weaponCrosshairY =
                                (1.0f - (y * 0.5f + 0.5f)) * m_screenHeight;
                        }
                    }
                }
            }
        }
    }
    if (isPlayMode && simulationRunning)
    {
        // Выстрелы выполняются после позы/физики: так дуло NPC уже находится в
        // актуальной руке. Оба WeaponSystem пишут урон в общую DamageSystem.
        WeaponSystem::Update(m_sceneManager.GetECSRegistry(),
            m_damageSystem, gameInput, m_camera.get(),
            PhysicsWorld::Get().GetWorld(), m_direct3D->GetDevice(),
            m_jobSystem,
            m_physicsDebugRenderer, m_physicsDebugSettings,
            weaponShotRayValid ? &weaponShotRay : nullptr);
        // Вторая часть NPC-кадра находится в том же NpcLogicFlow.h: только
        // после позы и физики можно проверить настоящее дуло и выпустить пулю.
        NpcLogicFlow::FireAfterPose(m_sceneManager.GetECSRegistry(),
            PhysicsWorld::Get().GetWorld(), m_damageSystem,
            m_direct3D->GetDevice(), m_jobSystem, m_physicsDebugRenderer,
            m_physicsDebugSettings);
    }

    // Batch mode exercised the same decisions, Bullet, pose and shot systems.
    // Keep model resources on D3D11 but skip all scene rendering and Present.
    if (m_battleOptions)
    {
        finishBattleStage(m_battleAfterSceneMs,
            m_battleCurrentTiming.afterSceneMs);
        return simulationRunning && FinishBattleQaTick();
    }

    // =====================================================
    // 6. Debug visualizer
    // =====================================================
    if (m_debugVisualizer)
    {
        m_debugVisualizer->UpdateFromWorld(
            PhysicsWorld::Get().GetWorld()
        );
    }

    // =====================================================
    // 7. Editor-only tools
    // =====================================================
    if (isEditorMode)
    {
        imguiWantsMouse =
            m_editorUI.WantCaptureMouse()
            || ImGuizmo::IsOver()
            || ImGuizmo::IsUsing();

        if (!imguiWantsMouse && m_dragDropSystem)
        {
            m_dragDropSystem->Update(
                m_viewMatrix,
                m_projMatrix,
                m_screenWidth,
                m_screenHeight,
                m_lightSpheres,
                [this](const auto& req)
                {
                    SpawnObjectFromRequest(req);
                });
        }
    }
    // =====================================================
    // 8. Render 3D scene
    // =====================================================
    Entity selectedEntity = INVALID_ENTITY;

    if (isEditorMode &&
        m_editorUI.GetSelectedType() == EditorUI::SelectedType::Object)
    {
        selectedEntity = m_editorUI.GetSelectedEntity();
    }

    if (NpcSimulationStudio::drawBodyZones && m_physicsDebugRenderer)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity subject = isPlayMode && NpcSimulationStudio::inspectedNpc != INVALID_ENTITY
            ? NpcSimulationStudio::inspectedNpc : selectedEntity;
        const auto* vitals = registry.GetComponent<CharacterVitalsComponent>(subject);
        const auto* transform = registry.GetComponent<TransformComponent>(subject);
        if (vitals && transform)
        {
            const auto* movement = registry.GetComponent<CharacterMovement>(subject);
            const auto* controller = registry.GetComponent<CharacterController>(subject);
            const auto& layout = vitals->body.layout;
            const float height = movement && movement->isCrouching
                ? layout.crouchedHeight : layout.standingHeight;
            const auto rotation = XMMatrixRotationX(transform->rotation.x) *
                XMMatrixRotationY(transform->rotation.y) * XMMatrixRotationZ(transform->rotation.z);
            constexpr int edges[][2] = {{0,1},{0,2},{0,4},{1,3},{1,5},{2,3},
                {2,6},{3,7},{4,5},{4,6},{5,7},{6,7}};
            for (const auto& zone : CharacterBodyZones(layout, height,
                controller ? controller->capsuleRadius : 0.4f))
            {
                XMFLOAT3 corners[8]{};
                for (int i = 0; i < 8; ++i)
                {
                    const XMFLOAT3 local{(i & 1) ? zone.maximum.x : zone.minimum.x,
                        (i & 2) ? zone.maximum.y : zone.minimum.y,
                        (i & 4) ? zone.maximum.z : zone.minimum.z};
                    XMStoreFloat3(&corners[i], XMVectorAdd(XMVector3TransformNormal(
                        XMLoadFloat3(&local), rotation), XMLoadFloat3(&transform->position)));
                }
                std::vector<XMFLOAT3> lines;
                lines.reserve(24);
                for (const auto& edge : edges)
                {
                    lines.push_back(corners[edge[0]]);
                    lines.push_back(corners[edge[1]]);
                }
                m_physicsDebugRenderer->AddNavigationLines(lines, zone.color, 0.001f);
            }
        }
    }

    PhysicsDebugSettings framePhysicsDebugSettings = m_physicsDebugSettings;
    if (isPlayMode)
    {
        framePhysicsDebugSettings.showColliders = false;
        framePhysicsDebugSettings.showContacts = false;
        framePhysicsDebugSettings.showAABB = false;
        framePhysicsDebugSettings.showCenterOfMass = false;
        framePhysicsDebugSettings.showVelocity = false;
        framePhysicsDebugSettings.showInteractionRays = false;
        framePhysicsDebugSettings.showComplexMeshWireframes = false;
    }

    // ---------------------------------------------------------------------
    // NAVMESH WORLD DEBUG
    // ---------------------------------------------------------------------
    // Линии живут один кадр и каждый кадр берутся из актуального кеша Detour.
    // Поэтому после Force repath/Rebuild визуализация меняется сразу и никогда
    // не остаётся висеть в мире от предыдущего маршрута.
    NpcNavMeshDebugDrawSettings& navDraw =
        NpcNavMeshSystem::GetDebugDrawSettings();
    if (navDraw.enabled && m_physicsDebugRenderer)
    {
        std::vector<Entity> drawnNavigationRooms;
        auto drawNpcNavigation = [&](Entity debugNpc)
        {
        const NpcNavMeshDebugInfo navInfo =
            NpcNavMeshSystem::GetDebugInfo(debugNpc);
        const float yOffset = navDraw.heightOffset;
        constexpr float oneFrameLifetime = 0.001f;

        auto drawLinePairs = [&](const std::vector<XMFLOAT3>& lines, const XMFLOAT4& color)
        {
            if (lines.size() < 2)
                return;
            std::vector<XMFLOAT3> lifted = lines;
            for (XMFLOAT3& point : lifted)
                point.y += yOffset;
            m_physicsDebugRenderer->AddNavigationLines(
                lifted, color, oneFrameLifetime);
        };

        if (navDraw.drawMesh && !navInfo.meshEdges.empty() &&
            std::find(drawnNavigationRooms.begin(), drawnNavigationRooms.end(), navInfo.room) == drawnNavigationRooms.end())
        {
            drawnNavigationRooms.push_back(navInfo.room);
            // Оранжевый сразу выдаёт аварийную сетку "только пол". Голубой
            // означает, что препятствия действительно вошли в NavMesh.
            const XMFLOAT4 meshColor = navInfo.floorOnlyFallback
                ? XMFLOAT4{ 1.0f, 0.42f, 0.05f, 1.0f }
                : XMFLOAT4{ 0.05f, 0.90f, 1.0f, 1.0f };
            drawLinePairs(navInfo.meshEdges, meshColor);
        }

        if (navDraw.drawObstacleAabbs)
            drawLinePairs(navInfo.obstacleEdges, XMFLOAT4{ 1.0f, 0.08f, 0.08f, 0.65f });

        if (navDraw.drawPath && !navInfo.path.empty())
        {
            const XMFLOAT4 pathColor{ 1.0f, 0.92f, 0.05f, 1.0f };
            std::vector<XMFLOAT3> pathLines;
            pathLines.reserve((navInfo.path.size() - 1) * 2);
            for (size_t i = 1; i < navInfo.path.size(); ++i)
            {
                pathLines.push_back(navInfo.path[i - 1]);
                pathLines.push_back(navInfo.path[i]);
            }
            drawLinePairs(pathLines, pathColor);

            // Крест на текущем waypoint — пурпурный; последний target — красный.
            auto makeCross = [&](const XMFLOAT3& point, float radius)
            {
                return std::vector<XMFLOAT3>{
                    { point.x - radius, point.y, point.z },
                    { point.x + radius, point.y, point.z },
                    { point.x, point.y, point.z - radius },
                    { point.x, point.y, point.z + radius }
                };
            };
            const size_t next = (std::min)(
                static_cast<size_t>((std::max)(0, navInfo.currentWaypoint)),
                navInfo.path.size() - 1);
            drawLinePairs(
                makeCross(navInfo.path[next], 0.28f),
                XMFLOAT4{ 1.0f, 0.05f, 1.0f, 1.0f });
            drawLinePairs(
                makeCross(navInfo.path.back(), 0.38f),
                XMFLOAT4{ 1.0f, 0.12f, 0.05f, 1.0f });
        }

        if (navDraw.drawPath && navInfo.dynamicAvoidanceActive)
        {
            // Оранжевая стрелка - кратковременный steering поверх жёлтого
            // Detour-пути. Красный AABB рядом принадлежит динамическому телу и
            // не является частью запечённого NavMesh.
            drawLinePairs(
                std::vector<XMFLOAT3>{ navInfo.avoidanceStart, navInfo.avoidancePoint },
                XMFLOAT4{ 1.0f, 0.45f, 0.05f, 1.0f });
            drawLinePairs(
                std::vector<XMFLOAT3>{
                    { navInfo.avoidancePoint.x - 0.25f, navInfo.avoidancePoint.y,
                        navInfo.avoidancePoint.z },
                    { navInfo.avoidancePoint.x + 0.25f, navInfo.avoidancePoint.y,
                        navInfo.avoidancePoint.z },
                    { navInfo.avoidancePoint.x, navInfo.avoidancePoint.y,
                        navInfo.avoidancePoint.z - 0.25f },
                    { navInfo.avoidancePoint.x, navInfo.avoidancePoint.y,
                        navInfo.avoidancePoint.z + 0.25f }
                },
                XMFLOAT4{ 1.0f, 0.45f, 0.05f, 1.0f });
        }
        };
        // Все маршруты видны без выбора конкретного NPC в редакторе.
        if (navDraw.allNpcs)
            m_sceneManager.GetECSRegistry().ForEach<NpcBrainComponent>(
                [&](Entity npc, NpcBrainComponent&) { drawNpcNavigation(npc); });
        else drawNpcNavigation(m_editorUI.GetSelectedEntity());
        if (navDraw.drawCoverPoints)
        {
            m_sceneManager.GetECSRegistry().ForEach<NpcCoverPointComponent, TransformComponent>(
                [&](Entity, NpcCoverPointComponent& cover, TransformComponent& transform) {
                    XMFLOAT3 point = transform.position, peek{};
                    XMStoreFloat3(&peek, XMVector3TransformCoord(XMLoadFloat3(&cover.peekOffset), transform.GetWorldMatrix()));
                    point.y += navDraw.heightOffset;
                    peek.y += navDraw.heightOffset;
                    std::vector<XMFLOAT3> lines{ {point.x-0.3f,point.y,point.z}, {point.x+0.3f,point.y,point.z},
                        {point.x,point.y,point.z-0.3f}, {point.x,point.y,point.z+0.3f}, point, peek,
                        point, {point.x,point.y+cover.protectionHeight,point.z} };
                    m_physicsDebugRenderer->AddNavigationLines(lines,
                        cover.enabled ? XMFLOAT4{0.2f,1.0f,0.2f,1.0f} : XMFLOAT4{0.5f,0.5f,0.5f,1.0f}, 0.001f);
                });
        }
        if (navDraw.drawCoverQueries)
        {
            // Эти линии — снимок последнего полного поиска, а не лучи зрения.
            // Красный: кандидат не защищён. Голубой: проверялся выход из-за
            // края. Жёлтый: допустимый кандидат. Зелёный крест: победитель.
            auto drawCoverQueryForNpc = [&](Entity npc)
            {
                const auto* tactical = m_sceneManager.GetECSRegistry()
                    .GetComponent<NpcTacticalComponent>(npc);
                if (!tactical)
                    return;

                auto drawQueryPairs = [&](const std::vector<XMFLOAT3>& source,
                    const XMFLOAT4& color)
                {
                    if (source.size() < 2)
                        return;
                    std::vector<XMFLOAT3> lifted = source;
                    for (XMFLOAT3& point : lifted)
                        point.y += navDraw.heightOffset;
                    m_physicsDebugRenderer->AddNavigationLines(
                        lifted, color, 0.001f);
                };

                drawQueryPairs(tactical->dynamicCoverRejectedRays,
                    XMFLOAT4{ 1.0f, 0.12f, 0.08f, 0.75f });
                drawQueryPairs(tactical->currentProtectionRays, DirectX::XMFLOAT4(0.2f, 0.8f, 1.0f, 1.0f));
                drawQueryPairs(tactical->dynamicCoverPeekRays,
                    XMFLOAT4{ 0.10f, 0.75f, 1.0f, 0.80f });
                drawQueryPairs(tactical->dynamicCoverAcceptedRays,
                    XMFLOAT4{ 1.0f, 0.80f, 0.08f, 0.75f });

                if (tactical->dynamicCoverActive)
                {
                    XMFLOAT3 point = tactical->coverPosition;
                    point.y += navDraw.heightOffset + 0.06f;
                    const std::vector<XMFLOAT3> selected{
                        { point.x - 0.38f, point.y, point.z },
                        { point.x + 0.38f, point.y, point.z },
                        { point.x, point.y, point.z - 0.38f },
                        { point.x, point.y, point.z + 0.38f }
                    };
                    m_physicsDebugRenderer->AddNavigationLines(selected,
                        XMFLOAT4{ 0.10f, 1.0f, 0.20f, 1.0f }, 0.001f);
                }
            };

            if (navDraw.allNpcs)
                m_sceneManager.GetECSRegistry().ForEach<NpcTacticalComponent>(
                    [&](Entity npc, NpcTacticalComponent&)
                    {
                        drawCoverQueryForNpc(npc);
                    });
            else
                drawCoverQueryForNpc(
                    NpcSimulationStudio::inspectedNpc != INVALID_ENTITY
                        ? NpcSimulationStudio::inspectedNpc
                        : m_editorUI.GetSelectedEntity());
        }
    }
    m_renderer->SetFirstPersonView(
        isPlayMode && !logicStudio && m_cameraController.IsFirstPerson(),
        m_gameplayController.GetPlayerEntity());
    m_renderer->RenderFrame(
        m_direct3D->GetDeviceContext(),
        m_viewMatrix,
        m_projMatrix,
        selectedEntity,
        framePhysicsDebugSettings
    );

    auto& areas =
        m_sceneManager.GetECSRegistry()
        .GetComponents<WorldAreaComponent>();

    for (auto& [entity, area] : areas)
    {
        if (!area.enabled || !m_sceneManager.IsObjectActive(entity))
            continue;

        m_areaDebugRenderer.Render(
            m_direct3D->GetDeviceContext(),
            area,
            m_viewMatrix,
            m_projMatrix,
            m_colorShader);
    }

    if (isEditorMode)
    {
        auto& registry = m_sceneManager.GetECSRegistry();
        for (auto& [entity, trigger] :
            registry.GetComponents<TriggerZoneComponent>())
        {
            if (!trigger.enabled || !trigger.showDebugShape ||
                !m_sceneManager.IsObjectActive(entity))
            {
                continue;
            }

            const auto* transform =
                registry.GetComponent<TransformComponent>(entity);
            if (!transform)
                continue;

            XMFLOAT3 center{};
            XMStoreFloat3(
                &center,
                XMVector3TransformCoord(
                    XMLoadFloat3(&trigger.localCenter),
                    transform->GetWorldMatrix()));

            if (trigger.shape == TriggerZoneShape::Sphere)
            {
                const float scale = (std::max)({
                    std::abs(transform->scale.x),
                    std::abs(transform->scale.y),
                    std::abs(transform->scale.z) });
                const float diameter =
                    std::abs(trigger.sphereRadius) * scale * 2.0f;
                m_areaDebugRenderer.RenderSphere(
                    m_direct3D->GetDeviceContext(),
                    center,
                    diameter,
                    trigger.debugColor,
                    m_viewMatrix,
                    m_projMatrix,
                    m_colorShader);
            }
            else
            {
                const XMFLOAT3 size = {
                    std::abs(trigger.boxHalfExtents.x * transform->scale.x) * 2.0f,
                    std::abs(trigger.boxHalfExtents.y * transform->scale.y) * 2.0f,
                    std::abs(trigger.boxHalfExtents.z * transform->scale.z) * 2.0f };
                m_areaDebugRenderer.RenderVolume(
                    m_direct3D->GetDeviceContext(),
                    center,
                    size,
                    transform->rotation,
                    trigger.debugColor,
                    m_viewMatrix,
                    m_projMatrix,
                    m_colorShader);
            }
        }
    }


    // =====================================================
    // 9. Editor UI
    // =====================================================
    if (isEditorMode)
    {
        m_editorUI.Update(m_sceneManager);

        RenderCompartmentCornerHandles();
        RenderCompoundCornerHandles();
        HandleCompartmentGizmo();

        ProcessEditorRequests();

        m_editorUI.Render();

        if (m_sceneManager.GetWorldSettings().skyboxReloadPending)
        {
            if (ReloadSkyBox(m_sceneManager.GetWorldSettings().skyboxPath))
            {
            }
            else
            {
                OutputDebugStringA(("Failed to reload skybox from WorldSettings: " + m_sceneManager.GetWorldSettings().skyboxPath + "\n").c_str());
            }
            m_sceneManager.GetWorldSettings().skyboxReloadPending = false;
        }
    }
    else
    {
        m_editorUI.UpdatePlayOverlay(m_sceneManager, m_playUiCursorActive);
        m_editorUI.RenderSocketStudioGizmo(
            m_sceneManager, m_viewMatrix, m_projMatrix);
        if (m_editorUI.ConsumeWeaponVisualReloadRequest())
            SetupTestRifleVisuals();
        m_editorUI.Render();
    }
    // Панель устройства появляется только при взгляде на кислородный генератор.
    if (isPlayMode)
    {
        m_oxygenGeneratorHud.Render(
            dwrite_text,
            m_sceneManager.GetECSRegistry(),
            m_interactionSystem.GetOpenedEntity(),
            static_cast<float>(m_screenWidth));

        m_generatorHud.Render(
            dwrite_text,
            m_sceneManager.GetECSRegistry(),
            m_interactionSystem.GetOpenedEntity(),
            static_cast<float>(m_screenWidth),
            m_inputManager);
    }


    if (isPlayMode)
    {
        GameHudStats hudStats;
        hudStats.frameMs = dt > 0.0f ? dt * 1000.0f : 0.0f;
        if (m_renderer)
        {
            const auto& renderStats = m_renderer->GetLastFrameStats();
            hudStats.renderCpuMs = renderStats.renderCpuMs;
            hudStats.activeMeshObjects = renderStats.activeMeshObjects;
            hudStats.mainRenderedObjects = renderStats.mainRenderedObjects;
            hudStats.shadowRenderedObjects = renderStats.shadowRenderedObjects;
        }

        const auto& crew = CrewTaskCoordinator::GetSnapshot();
        hudStats.availableCrew = crew.availableCrew;
        hudStats.busyCrew = crew.busyCrew;
        hudStats.openCrewTasks = crew.openTasks;
        hudStats.simulationPaused = timer.IsPaused();
        hudStats.timeScale = timer.GetTimeScale();

        GameHudContext hudContext;
        hudContext.showObserverRadio = observerFreeFly;
        hudContext.russianRadio = NpcSimulationStudio::russianInterface;
        hudContext.observedNpc = logicStudio ? NpcSimulationStudio::inspectedNpc : INVALID_ENTITY;
        hudContext.interactionBinding =
            m_gameplayInputSystem.GetBindingLabel(GameAction::Interact);
        hudContext.useWeaponCrosshair = weaponCrosshairValid;
        hudContext.weaponCrosshairX = weaponCrosshairX;
        hudContext.weaponCrosshairY = weaponCrosshairY;
        hudContext.interactionPrompt = m_interactionSystem.GetPrompt();
        hudContext.interactionTarget = m_interactionSystem.GetHoveredEntity();

        auto& registry = m_sceneManager.GetECSRegistry();
        const Entity openedEntity = m_interactionSystem.GetOpenedEntity();
        if (registry.HasComponent<NPCComponent>(openedEntity))
            hudContext.openedNpc = openedEntity;

        const auto& inventoryFeedback = m_weaponPickupSystem.GetFeedback();
        const auto& triggerFeedback = m_triggerActionSystem.GetFeedback();
        if (inventoryFeedback.visible)
        {
            hudContext.notification = inventoryFeedback.message;
            hudContext.notificationSuccess = inventoryFeedback.success;
        }
        else if (triggerFeedback.visible)
        {
            hudContext.notification = triggerFeedback.message;
            hudContext.notificationSuccess = true;
        }

        m_gameHud.Render(
            dwrite_text,
            registry,
            m_gameplayController.GetPlayerEntity(),
            dt,
            static_cast<float>(m_screenWidth),
            static_cast<float>(m_screenHeight),
            gameInput,
            m_worldEventLog,
            hudStats,
            hudContext);
    }

    // Render last so urgent development messages stay visible above normal HUD.
    // SetEnabled(false) turns the overlay into a no-op without removing calls.
    DebugHud::Get().Render(
        dwrite_text,
        static_cast<float>(m_screenWidth),
        static_cast<float>(m_screenHeight));
    


    // =====================================================
    // 10. Present
    // =====================================================
    if (m_weaponQA) CaptureWeaponQAFrame();
    m_direct3D->EndScene();
    if (m_weaponDemo) ++m_weaponQAFrame;
    if (m_weaponQA && m_weaponQAFrame > (std::wcsstr(GetCommandLineW(), L"--pose-review") ? 575 : 820)) return false;

    return true;
}

// ============================================================================
// SyncCompartmentPositions — синхронизация позиций отсеков с подлодкой
// ============================================================================
void ApplicationClass::SyncCompartmentPositions()
{
    auto& registry = m_sceneManager.GetECSRegistry();
    auto& compartmentPool = registry.GetComponents<CompartmentComponent>();
    auto& transformPool = registry.GetComponents<TransformComponent>();
    auto& subPool = registry.GetComponents<SubmarineComponent>();

    for (auto& [entity, comp] : compartmentPool)
    {
        auto* subLink = subPool.Get(entity);
        if (!subLink || subLink->submarineRoot == INVALID_ENTITY) continue;
        if (entity == subLink->submarineRoot) continue;  // Пропускаем корень

        auto* rootTransform = transformPool.Get(subLink->submarineRoot);
        auto* compartmentTransform = transformPool.Get(entity);
        if (!rootTransform || !compartmentTransform) continue;

        // Поворачиваем локальное смещение на угол подлодки
        XMMATRIX rootRotation = XMMatrixRotationRollPitchYaw(
            rootTransform->rotation.x,
            rootTransform->rotation.y,
            rootTransform->rotation.z);

        XMVECTOR localOffset = XMLoadFloat3(&comp.localCenter);
        XMVECTOR rotatedOffset = XMVector3TransformCoord(localOffset, rootRotation);

        // Мировая позиция = позиция подлодки + повёрнутое смещение
        XMVECTOR rootPos = XMLoadFloat3(&rootTransform->position);
        XMVECTOR worldPos = XMVectorAdd(rootPos, rotatedOffset);

        // Обновляем трансформ отсека
        XMFLOAT3 newPos;
        XMStoreFloat3(&newPos, worldPos);
        compartmentTransform->position = newPos;
        compartmentTransform->rotation = rootTransform->rotation;
    }
}

// ============================================================================
// UpdatePhysics — все системы физики в правильном порядке
// ============================================================================
void ApplicationClass::UpdatePhysics(float dt)
{   
    if (dt <= 0.f) return;

    auto& registry = m_sceneManager.GetECSRegistry();
  
    // 1. Затопление отсеков
    FloodingSystem::Update(registry, dt, m_sceneManager.GetWaterLevel());

    // 2. Создание джойнтов из редактора (ДО физики!)
    JointConnectionSystem::Update(registry);

    // 3. Обновление подлодок
    auto& subPool = registry.GetComponents<SubmarineComponent>();
    for (auto& [entity, subComp] : subPool)
    {
        if (subComp.submarineRoot == entity)  // Только корневые
            SubmarineSystem::UpdateSubmarine(registry, entity);
    }

    // 4. Физика
    PhysicsSystem::Update(registry, dt, m_sceneManager.GetWaterLevel());

    // 5. Обнаружение сломанных джойнтов (ПОСЛЕ физики!)
    SubmarineJointSystem::Update(registry, dt);

    // 6. Давление и ремонт
    PressureSystem::Update(registry, dt, m_sceneManager.GetWaterLevel());
}

// ============================================================================
// UpdateWaterAnimation — анимация воды (UV смещение)
// ============================================================================
void ApplicationClass::UpdateWaterAnimation(float dt)
{
    auto& meshPool = m_sceneManager.GetECSRegistry().GetComponents<MeshRendererComponent>();
    for (auto& [entity, mesh] : meshPool)
    {
        if (!m_sceneManager.IsObjectActive(entity) || !mesh.material) continue;
        auto* shader = mesh.material->GetShader();
        if (!shader || shader->GetType() != ShaderType::Water) continue;

        float t = mesh.material->GetWaterTranslation();
        t += dt * 0.001f;
        if (t > 1.0f) t -= 1.0f;
        mesh.material->SetWaterTranslation(t);
    }
}

// ============================================================================
// HandleCompartmentGizmo — ImGuizmo для редактирования отсеков
// ============================================================================
void ApplicationClass::HandleCompartmentGizmo()
{
    if (!m_editorUI.IsEditingCompartment() || !m_compartmentRenderer)
        return;

    auto& registry = m_sceneManager.GetECSRegistry();
    auto* comp = registry.GetComponent<CompartmentComponent>(
        m_editorUI.GetEditingCompartmentEntity());

    if (!comp || !m_camera) return;

    // -- Находим мировую матрицу корневой подлодки -----------------------------
    XMMATRIX worldMatrix = XMMatrixIdentity();
    {
        auto& subPool = registry.GetComponents<SubmarineComponent>();
        auto& transformPool = registry.GetComponents<TransformComponent>();

        auto* subLink = subPool.Get(m_editorUI.GetEditingCompartmentEntity());
        if (subLink && subLink->submarineRoot != INVALID_ENTITY)
        {
            auto* rt = transformPool.Get(subLink->submarineRoot);
            if (rt) worldMatrix = rt->GetWorldMatrix();
        }
        else
        {
            auto* st = transformPool.Get(m_editorUI.GetEditingCompartmentEntity());
            if (st) worldMatrix = st->GetWorldMatrix();
        }
    }

    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0, 0, ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y);

    XMMATRIX view, proj;
    m_camera->GetViewMatrix(view);
    m_direct3D->GetProjectionMatrix(proj);

    // Текущая трансформация отсека (центр + размер как масштаб)
    XMMATRIX compartmentTransform =
        XMMatrixScaling(m_editorUI.GetCompartmentSize().x,
            m_editorUI.GetCompartmentSize().y,
            m_editorUI.GetCompartmentSize().z) *
        XMMatrixTranslation(m_editorUI.GetCompartmentCenter().x,
            m_editorUI.GetCompartmentCenter().y,
            m_editorUI.GetCompartmentCenter().z);

    float matrix[16];
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(matrix), compartmentTransform);

    ImGuizmo::OPERATION op = (m_editorUI.GetCompartmentEditMode() == EditorUI::CompartmentEditMode::Move)
        ? ImGuizmo::TRANSLATE
        : ImGuizmo::SCALE;

    // Рисуем гизмо
    if (ImGuizmo::Manipulate(
        reinterpret_cast<const float*>(&view),
        reinterpret_cast<const float*>(&proj),
        op,
        ImGuizmo::LOCAL,
        matrix))
    {
        // Пересчитываем из матрицы обратно в позицию/размер
        XMFLOAT4X4 floatMat;
        memcpy(&floatMat, matrix, sizeof(XMFLOAT4X4));
        XMMATRIX newTransform = XMLoadFloat4x4(&floatMat);

        XMFLOAT3 newCenter, newScale;
        XMStoreFloat3(&newCenter, newTransform.r[3]);
        XMStoreFloat3(&newScale, newTransform.r[0]);

        m_editorUI.SetCompartmentCenter(newCenter);
        m_editorUI.SetCompartmentSize(newScale);
        m_editorUI.ApplyCompartmentCacheToComponent(comp);
    }
}

// ============================================================================
// ProcessEditorRequests — обработка save/load/spawn запросов от EditorUI
// ============================================================================
void ApplicationClass::ProcessEditorRequests()
{
    // Spawn request
    {
        auto req = m_editorUI.ConsumeSpawnRequest();
        if (req.pending)
            SpawnObjectFromRequest(req);
    }

    // Ship import request
    {
        auto req = m_editorUI.ConsumeImportShipRequest();
        if (req.pending)
        {
            if (m_sceneManager.HasImportedShip())
            {
                OutputDebugStringA("[ImportShip] Ship already exists. Ignoring duplicate SpawnShip request.\n");
            }
            else
            {
                const bool submitted = m_sceneManager.RequestShipImportAsync(
                    req.path

                );

                if (!submitted)
                {
                    OutputDebugStringA(
                        "[ImportShip] Async import request was rejected.\n");
                }
            }
        }
    }
    // Save request
    {
        auto req = m_editorUI.ConsumeSaveRequest();
        if (req.pending)
        {
            if (m_sceneManager.SaveScene(req.path))
            {
                m_sceneManager.SaveScene("levels/Level.json");
            }
            else
            {
                OutputDebugStringA(("Failed to save scene to " + req.path + "\n").c_str());
            }

        }
    }

    if (m_editorUI.ConsumeRebuildGrassRequest() && m_grassRenderer)
    {
        auto& areas = m_sceneManager
            .GetECSRegistry()
            .GetComponents<WorldAreaComponent>();

        m_grassRenderer->GenerateAreas(
            m_direct3D->GetDevice(),
            areas);
    }

    // Load request
    {
        auto req = m_editorUI.ConsumeLoadRequest();
        if (req.pending)
        {
            m_sceneManager.LoadScene(req.path,
                m_direct3D->GetDevice(), m_direct3D->GetDeviceContext());
        }
    }

    const auto arenaAction = m_editorUI.ConsumeArenaAction();
    using ArenaAction = EditorUI::ArenaAction;
    if (arenaAction == ArenaAction::None)
        return;

    auto* device = m_direct3D->GetDevice();
    auto* context = m_direct3D->GetDeviceContext();
    if (arenaAction == ArenaAction::Open || arenaAction == ArenaAction::Run)
    {
        // Run starts the current arena if it was edited or populated in this
        // session. Open is the explicit reset to the bundled scenario.
        const bool run = arenaAction == ArenaAction::Run;
        const bool load = !run || !m_sceneManager.IsCombatArenaLoaded();
        if (load)
        {
            m_editorUI.CloseSocketStudio(m_sceneManager);
            if (!m_sceneManager.LoadScene(SceneManager::CombatArenaFilename, device, context))
            {
                m_editorUI.ReportArenaAction("Could not open the training arena.");
                return;
            }
            NpcSimulationStudio::ClearHistory();
            m_loadedWeaponProfiles.clear();
            // The editor's default camera starts inside the arena's south
            // approach wall. Show the full layout when opening a fresh arena.
            m_camera->SetPosition(0.0f, 21.0f, -28.0f);
            m_camera->SetRotation(32.0f, 0.0f, 0.0f);
        }
        m_cameraController.SetPlayViewMode(CameraController::PlayViewMode::ThirdPerson);
        m_startArenaPlay = run;
        m_editorUI.ReportArenaAction(run ? "Starting training arena." : "Training arena opened.",
            INVALID_ENTITY, load);
        return;
    }

    using ArenaCharacter = SceneManager::ArenaCharacter;
    const auto kind = arenaAction == ArenaAction::SpawnPlayer ? ArenaCharacter::Player
        : arenaAction == ArenaAction::SpawnIridian ? ArenaCharacter::Iridian
        : ArenaCharacter::Sirius;
    std::string status;
    const Entity spawned = m_sceneManager.SpawnArenaCharacter(kind, device, context, status);
    m_editorUI.ReportArenaAction(status, spawned);
}
// ============================================================================
// SpawnObjectFromRequest
// ============================================================================
// ============================================================================
// SpawnObjectFromRequest
// ============================================================================
void ApplicationClass::SpawnObjectFromRequest(const EditorUI::SpawnRequest& req)
{
    ID3D11Device* device = m_direct3D->GetDevice();
    ID3D11DeviceContext* context = m_direct3D->GetDeviceContext();

    std::string modelPathLower = req.modelPath;
    std::transform(modelPathLower.begin(), modelPathLower.end(),
        modelPathLower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    const bool isGlb =
        modelPathLower.ends_with(".glb") ||
        modelPathLower.ends_with(".gltf");

    // Keep editor Spawn deterministic: the object the user selected must be the
    // object that appears immediately. Heavy ship loading has its own async path.
    const bool useAsyncMesh = false;

    AssimpModelClass* model = nullptr;
    if (useAsyncMesh)
    {
        model = m_sceneManager.GetLightModel();
        if (!model)
            model = m_lightSphereModel;

        m_assetLoadSystem.RequestMeshLoad(req.modelPath);
    }
    else
    {

        model = m_sceneManager.GetOrCreateModel(
            req.modelPath, device, context, req.texturePath);
    }

    if (!model)
    {
        OutputDebugStringA("SpawnObjectFromRequest: model FAILED\n");
        return;
    }
    AssimpModelClass* collisionModel = nullptr;

    if (req.useSeparateCollisionMesh)
    {
        collisionModel = m_sceneManager.GetOrCreateModel(
            req.collisionModelPath,
            device,
            context,
            "", // Физическому мешу текстура не нужна
            false
        );

        if (!collisionModel)
        {
            OutputDebugStringA(
                ("Collision mesh not found: " +
                    req.collisionModelPath + "\n").c_str()
            );

            return;
        }
    }

    auto* mat = new MaterialClass();
    if (!mat->Initialize(device, L"SpawnedMaterial"))
    {
        delete mat;
        return;
    }

    // The flattened asynchronous mesh currently has one material slot. Use the
    // regular light shader until per-material GLB streaming is implemented.
    ShaderBaseClass* initShader = useAsyncMesh
        ? static_cast<ShaderBaseClass*>(m_lightShader)
        : (isGlb
            ? static_cast<ShaderBaseClass*>(m_pbrShader)
            : static_cast<ShaderBaseClass*>(m_lightShader));
    if (!initShader)
    {
        OutputDebugStringA("SpawnObjectFromRequest: initial shader is NULL!\n");
        delete mat;
        return;
    }

    mat->SetShader(initShader);
    if (!isGlb)
    {
        if (!req.texturePath.empty())
        {
            auto tex = std::make_unique<TextureClass>();

            if (tex->Initialize(
                device,
                context,
                req.texturePath.c_str()))
            {
                mat->AdoptTexture(0, std::move(tex));
                mat->SetTexturePath(0, req.texturePath);
            }
            else if (m_defaultTexture)
            {
                mat->SetMainTexture(m_defaultTexture);
            }
        }
        else if (m_defaultTexture)
        {
            mat->SetMainTexture(m_defaultTexture);
        }
    }

    SpawnObjectDesc desc;
    desc.model = model;
    desc.material = mat;
    desc.name = "Object";
    desc.position = { req.posX, req.posY, req.posZ };

    desc.addInteraction = false;
    desc.interaction = InteractionComponent{ true, 3.0f, "Interact" };

    if (req.useSeparateCollisionMesh)
    {
        desc.addRigidBody = true;
        desc.rigidBody.collisionModel = collisionModel;
        desc.rigidBody.collisionModelPath = req.collisionModelPath;
        desc.rigidBody.useSeparateCollisionMesh = true;
        desc.rigidBody.shapeType = RigidBodyComponent::TriangleMesh;
        desc.rigidBody.mass = 0.0f;
        desc.rigidBody.isDynamic = false;
    }

    Entity newEntity = m_sceneManager.SpawnObject(std::move(desc));

    if (useAsyncMesh)
    {
        if (auto* mesh = m_sceneManager.GetObjectMesh(newEntity))
        {
            mesh->asyncModelPath = req.modelPath;
            mesh->useAsyncMesh = true;
        }
    }

    m_editorUI.SetSelection(EditorUI::SelectedType::Object, newEntity);
}





// ============================================================================
// RayIntersectsSphere
// ============================================================================
bool RayIntersectsSphere(const CameraClass::Ray& ray,
    const XMFLOAT3& sphereCenter, float sphereRadius)
{
    XMVECTOR L = XMVectorSubtract(XMLoadFloat3(&sphereCenter), XMLoadFloat3(&ray.origin));
    float t = XMVectorGetX(XMVector3Dot(L, XMLoadFloat3(&ray.direction)));
    if (t < 0.0f) return false;

    XMVECTOR directionScaled = XMVectorScale(XMLoadFloat3(&ray.direction), t);
    XMVECTOR closest = XMVectorAdd(XMLoadFloat3(&ray.origin), directionScaled);
    XMVECTOR sphereCenterVec = XMLoadFloat3(&sphereCenter);
    float dist = XMVectorGetX(XMVector3Length(XMVectorSubtract(closest, sphereCenterVec)));
    return dist <= sphereRadius;
}

// ============================================================================
// HandleDragDrop
// ============================================================================
void ApplicationClass::HandleDragDrop()
{
    if (m_editorUI.IsCornerEditActive() || m_editorUI.IsEditingCompartment())
        return;

    if (m_inputManager.IsDragging() && m_inputManager.IsLeftDown())
    {
        CameraClass::Ray ray = m_camera->CreatePickingRay(
            m_inputManager.GetMouseX(), m_inputManager.GetMouseY(),
            m_screenWidth, m_screenHeight, m_viewMatrix, m_projMatrix);

        if (!m_isDragging && m_pendingPickResult.IsValid())
        {
            switch (m_pendingPickResult.type)
            {
            case PickingSystem::PickedType::Light:

                break;
            case PickingSystem::PickedType::Object:
                if (auto* t = m_sceneManager.GetObjectTransform(
                    static_cast<Entity>(m_pendingPickResult.index)))
                    StartDraggingObject(m_pendingPickResult.index, ray, t->position, m_pendingPickResult.worldPosition);
                break;
            case PickingSystem::PickedType::Sprite:
                if (auto* spr = m_sceneManager.GetSprite(m_pendingPickResult.index))
                    StartDraggingSprite(m_pendingPickResult.index, ray, spr->GetPosition());
                break;
            }
        }

        if (m_isDragging)
            UpdateDraggedPosition(ray);

        return;
    }

    if (!m_inputManager.IsDragging() && !m_inputManager.IsLeftDown() && m_isDragging)
    {
        StopDragging();
        m_pendingPickResult = {};
        return;
    }

    if (m_inputManager.IsCameraMode())
        return;

    if (m_inputManager.IsLeftDown() && !m_isDragging)
    {
        m_pendingPickResult = m_pickingSystem.PickAt(
            m_inputManager.GetMouseX(), m_inputManager.GetMouseY(),
            *m_camera, m_viewMatrix, m_projMatrix,
            m_sceneManager, m_lightSpheres,
            m_screenWidth, m_screenHeight);

        if (m_pendingPickResult.IsValid())
        {
            switch (m_pendingPickResult.type)
            {
            case PickingSystem::PickedType::Object:
                m_editorUI.SetSelection(
                    EditorUI::SelectedType::Object,
                    static_cast<Entity>(m_pendingPickResult.index));
                break;
            case PickingSystem::PickedType::Light:
                m_editorUI.SetSelection(EditorUI::SelectedType::Light,
                    m_pendingPickResult.index);
                break;
            case PickingSystem::PickedType::Sprite:
                m_editorUI.SetSelection(EditorUI::SelectedType::Sprite,
                    m_pendingPickResult.index);
                break;
            }
        }
        else
        {
            m_pendingPickResult = {};
        }
    }
}

// ============================================================================
// Drag helpers
// ============================================================================


void ApplicationClass::StartDraggingSprite(int index,
    const CameraClass::Ray& pickRay, const XMFLOAT3& spritePos)
{
    m_isDragging = true;
    m_draggedSpriteIndex = index;
    m_draggedLightIndex = -1;
    m_draggedObjectIndex = -1;

    XMVECTOR toSprite = XMVectorSubtract(XMLoadFloat3(&spritePos), XMLoadFloat3(&pickRay.origin));
    m_dragDistance = max(1.0f, XMVectorGetX(XMVector3Length(toSprite)));
    m_dragOffset = { 0, 0, 0 };
}

void ApplicationClass::StartDraggingObject(int index,
    const CameraClass::Ray& pickRay,
    const XMFLOAT3& objPos,
    const XMFLOAT3& hitPos)
{
    m_isDragging = true;
    m_draggedObjectIndex = index;
    m_draggedLightIndex = -1;
    m_draggedSpriteIndex = -1;

    // Drag считается от точки попадания луча, а не от origin объекта.
    // Для ShipRoot это критично: кликаем по комнате, но двигаем весь root.
    XMVECTOR toHit = XMVectorSubtract(XMLoadFloat3(&hitPos), XMLoadFloat3(&pickRay.origin));
    m_dragDistance = max(1.0f, XMVectorGetX(XMVector3Length(toHit)));

    m_dragOffset = {
        objPos.x - hitPos.x,
        objPos.y - hitPos.y,
        objPos.z - hitPos.z
    };
}
void ApplicationClass::UpdateDraggedPosition(const CameraClass::Ray& ray)
{
    XMFLOAT3 newPos = {
        ray.origin.x + ray.direction.x * m_dragDistance + m_dragOffset.x,
        ray.origin.y + ray.direction.y * m_dragDistance + m_dragOffset.y,
        ray.origin.z + ray.direction.z * m_dragDistance + m_dragOffset.z
    };

    if (m_draggedLightIndex >= 0)
    {
        // m_sceneManager.SetLight(m_draggedLightIndex, newPos, XMFLOAT4(1, 1, 0.9f, 1), true);
    }
    else if (m_draggedSpriteIndex >= 0)
    {
        if (auto* spr = m_sceneManager.GetSprite(m_draggedSpriteIndex))
            spr->SetPosition(newPos.x, newPos.y, newPos.z);
    }
    else if (m_draggedObjectIndex >= 0)
    {
        if (auto* t = m_sceneManager.GetObjectTransform(
            static_cast<Entity>(m_draggedObjectIndex)))
        {
            t->position = newPos;
        }
    }
}

void ApplicationClass::StopDragging()
{
    m_isDragging = false;
    m_draggedObjectIndex = -1;
    m_draggedLightIndex = -1;
    m_draggedSpriteIndex = -1;
    m_dragDistance = 0.0f;
}

// ============================================================================
// BuildReflectionMatrix
// ============================================================================
XMMATRIX ApplicationClass::BuildReflectionMatrix(CameraClass* camera, float reflectY)
{
    XMFLOAT3 pos = camera->GetPosition();
    XMFLOAT3 rot = camera->GetRotation();

    float reflectedPosY = 2.0f * reflectY - pos.y;
    float pitch = rot.x * 0.0174532925f;
    float yaw = rot.y * 0.0174532925f;

    XMMATRIX rotMat = XMMatrixRotationRollPitchYaw(pitch, yaw, 0.0f);
    XMVECTOR forward = XMVector3TransformCoord(XMVectorSet(0, 0, 1, 0), rotMat);
    XMVECTOR up = XMVector3TransformCoord(XMVectorSet(0, 1, 0, 0), rotMat);

    XMVECTOR reflectPlane = XMVectorSet(0.0f, 1.0f, 0.0f, -reflectY);
    XMMATRIX reflectMat = XMMatrixReflect(reflectPlane);

    XMVECTOR reflPos = XMVectorSet(pos.x, reflectedPosY, pos.z, 1.0f);
    XMVECTOR reflForward = XMVector3TransformNormal(forward, reflectMat);
    XMVECTOR reflUp = XMVector3TransformNormal(up, reflectMat);

    return XMMatrixLookAtLH(reflPos, XMVectorAdd(reflPos, reflForward), reflUp);
}




// В ApplicationClass::CreateTestSubmarine()

void ApplicationClass::CreateTestSubmarine()
{
    auto& registry = m_sceneManager.GetECSRegistry();
    ID3D11Device* device = m_direct3D->GetDevice();
    ID3D11DeviceContext* context = m_direct3D->GetDeviceContext();

    AssimpModelClass* subModel = m_sceneManager.GetOrCreateModel(
        "assets/model/submarine.glb", device, context, "");
    if (!subModel) { OutputDebugStringA("[ERROR] Sub model failed!\n"); return; }

    Entity subRoot = registry.CreateEntity();
    registry.AddComponent<TransformComponent>(subRoot,
        TransformComponent{ {0, 10.0f, 0}, {0, 0, 0}, {1, 1, 1} });

    auto* subMat = new MaterialClass();
    subMat->Initialize(device, L"SubmarineMaterial");
    if (m_pbrShader) subMat->SetShader(m_pbrShader);
    else if (m_lightShader) subMat->SetShader(m_lightShader);
    else { delete subMat; return; }
    if (!m_pbrShader && m_defaultTexture) subMat->SetMainTexture(m_defaultTexture);

    registry.AddComponent<MeshRendererComponent>(subRoot,
        MeshRendererComponent{
            .model = subModel,
            .material = subMat
        });
    registry.AddComponent<SubmarineComponent>(subRoot, SubmarineComponent{ subRoot });
    registry.AddComponent<ActiveComponent>(subRoot, ActiveComponent{});

    // ==================================================================
    // КОЛЛИЗИЯ ПОДЛОДКИ: Compound из 3 частей (нос + тело + корма)
    // Каждая часть — capsule/cylinder, вместе дают форму "пули"
    // ==================================================================
    RigidBodyComponent subRB{};
    subRB.mass = 5000.0f;
    subRB.isCompound = true;

    // Часть 1: Центральный цилиндр (основной корпус)
    {
        RigidBodyComponent::CompoundElement body;
        body.type = RigidBodyComponent::CompoundElement::Cylinder;
        body.radius = 1.8f;
        body.height = 8.0f;
        body.localPosition = { 0.0f, 0.0f, 0.0f };
        // Поворот цилиндра вдоль оси Z (Bullet-цилиндр по умолчанию вдоль Y)
        // Поворачиваем на 90° вокруг Z чтобы он лёг горизонтально
        XMVECTOR qRot = XMQuaternionRotationAxis(XMVectorSet(0, 0, 1, 0),
            XM_PIDIV2);
        XMStoreFloat4(&body.localRotation, qRot);
        subRB.compoundElements.push_back(body);
    }

    // Часть 2: Носовая капсула (сужение спереди)
    {
        RigidBodyComponent::CompoundElement nose;
        nose.type = RigidBodyComponent::CompoundElement::Capsule;
        nose.radius = 1.4f;
        nose.height = 2.0f;
        nose.localPosition = { 5.0f, 0.0f, 0.0f }; // сдвиг вперёд по X
        XMVECTOR qRot = XMQuaternionRotationAxis(XMVectorSet(0, 0, 1, 0),
            XM_PIDIV2);
        XMStoreFloat4(&nose.localRotation, qRot);
        subRB.compoundElements.push_back(nose);
    }

    // Часть 3: Кормовая часть (срез сзади — чуть шире)
    {
        RigidBodyComponent::CompoundElement stern;
        stern.type = RigidBodyComponent::CompoundElement::Capsule;
        stern.radius = 1.6f;
        stern.height = 2.0f;
        stern.localPosition = { -5.0f, 0.0f, 0.0f }; // сдвиг назад по X
        XMVECTOR qRot = XMQuaternionRotationAxis(XMVectorSet(0, 0, 1, 0),
            XM_PIDIV2);
        XMStoreFloat4(&stern.localRotation, qRot);
        subRB.compoundElements.push_back(stern);
    }

    subRB.linearDamping = 0.5f;
    subRB.angularDamping = 0.8f;
    subRB.friction = 0.1f;

    registry.AddComponent<RigidBodyComponent>(subRoot, std::move(subRB));
    registry.AddComponent<BuoyancyComponent>(subRoot, BuoyancyComponent{ 1.0f, 0.5f });
    PhysicsSystem::CreateRigidBody(registry, subRoot);

    // ==================================================================
    // ОТСЕКИ: только логика + СТЕНЫ для персонажей
    // ==================================================================
    struct CompartmentDesc {
        const char* name;
        XMFLOAT3 localMin;
        XMFLOAT3 localMax;
        XMFLOAT3 localCenter;
    };

    std::vector<CompartmentDesc> compartments = {
        { "Bow",    {  2.0f, -1.5f, -1.8f}, { 5.0f, 1.5f, 1.8f}, { 3.5f, 0, 0} },
        { "Center", { -2.0f, -1.5f, -1.8f}, { 2.0f, 1.5f, 1.8f}, { 0.0f, 0, 0} },
        { "Stern",  { -5.0f, -1.5f, -1.8f}, {-2.0f, 1.5f, 1.8f}, {-3.5f, 0, 0} }
    };

    auto* subComp = registry.GetComponent<SubmarineComponent>(subRoot);
    auto* rootTransform = registry.GetComponent<TransformComponent>(subRoot);

    for (const auto& desc : compartments)
    {
        Entity compEntity = registry.CreateEntity();

        XMFLOAT3 worldPos;
        XMStoreFloat3(&worldPos,
            XMVectorAdd(
                XMLoadFloat3(&rootTransform->position),
                XMLoadFloat3(&desc.localCenter)));

        registry.AddComponent<TransformComponent>(compEntity,
            TransformComponent{ worldPos, {0,0,0}, {1,1,1} });

        CompartmentComponent compartment{};
        compartment.localMin = desc.localMin;
        compartment.localMax = desc.localMax;
        compartment.localCenter = desc.localCenter;
        compartment.RecalculateVolume();
        compartment.isSealed = true;
        registry.AddComponent<CompartmentComponent>(compEntity, compartment);

        SubmarineComponent link{};
        link.submarineRoot = subRoot;
        registry.AddComponent<SubmarineComponent>(compEntity, link);
        registry.AddComponent<ActiveComponent>(compEntity, ActiveComponent{});

        if (subComp) subComp->allCompartments.push_back(compEntity);
    }
}

void ApplicationClass::Render3DObjectsToShadowMap(
    ID3D11DeviceContext* context,
    const XMMATRIX& lightViewProj)
{
    auto& meshPool = m_sceneManager.GetECSRegistry()
        .GetComponents<MeshRendererComponent>();

    int renderedCount = 0;

    for (auto& [entity, mesh] : meshPool)
    {
        if (!m_sceneManager.IsObjectActive(entity)) continue;
        auto* transform = m_sceneManager.GetObjectTransform(entity);
        if (!transform || !mesh.model) continue;

        auto* mat = mesh.material;
        if (!mat || !mat->GetShader()) continue;

        ShaderType st = mat->GetShader()->GetType();

        if (st != ShaderType::Light && st != ShaderType::PBR)
            continue;

        XMMATRIX world = transform->GetWorldMatrix();

        // ВАЖНО: Устанавливаем vertex/index buffer для текущей модели!
        mesh.model->Render(context);

        m_shadowShader->Render(context,
            mesh.model->GetIndexCount(), world, lightViewProj);

        // DEBUG: Логируем каждый объект


        renderedCount++;
    }

    // ВАЖНЫЙ ЛОГ

    // Очищаем состояние
    {
        ID3D11Buffer* nullBuffers[6] = {};
        context->VSSetConstantBuffers(0, 6, nullBuffers);
        context->PSSetConstantBuffers(0, 6, nullBuffers);

        ID3D11ShaderResourceView* nullSRVs[8] = {};
        context->PSSetShaderResources(0, 8, nullSRVs);
    }
}


// ============================================================================
// RenderCompartmentCornerHandles — 8 угловых ручек для AABB отсека
// Вызывать ПОСЛЕ m_editorUI.Update() (ImGui уже начат), но ДО Render().
// ============================================================================
void ApplicationClass::RenderCompartmentCornerHandles()
{
    if (!m_editorUI.IsEditingCompartment()) return;

    auto& registry = m_sceneManager.GetECSRegistry();
    Entity compEnt = m_editorUI.GetEditingCompartmentEntity();
    auto* comp = registry.GetComponent<CompartmentComponent>(compEnt);
    if (!comp) return;

    // -- Находим мировую матрицу корневой подлодки -----------------------------
    XMMATRIX rootWorld = XMMatrixIdentity();
    {
        auto* subLink = registry.GetComponent<SubmarineComponent>(compEnt);
        if (subLink && subLink->submarineRoot != INVALID_ENTITY)
        {
            auto* rt = registry.GetComponent<TransformComponent>(subLink->submarineRoot);
            if (rt) rootWorld = rt->GetWorldMatrix();
        }
        else
        {
            auto* selfT = registry.GetComponent<TransformComponent>(compEnt);
            if (selfT) rootWorld = selfT->GetWorldMatrix();
        }
    }

    XMMATRIX view, proj;
    m_camera->GetViewMatrix(view);
    m_direct3D->GetProjectionMatrix(proj);
    XMMATRIX vp = view * proj;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x;
    const float H = io.DisplaySize.y;

    // -- 8 углов AABB ----------------------------------------------------------
    // Биты индекса: бит0=X(0>min,1>max), бит1=Y, бит2=Z
    auto getCornerLocal = [&](int idx) -> XMFLOAT3 {
        return {
            (idx & 1) ? comp->localMax.x : comp->localMin.x,
            (idx & 2) ? comp->localMax.y : comp->localMin.y,
            (idx & 4) ? comp->localMax.z : comp->localMin.z
        };
        };

    // Проецирует локальную точку отсека > пиксели экрана
    auto projectPoint = [&](const XMFLOAT3& localPt) -> ImVec2 {
        XMVECTOR v = XMLoadFloat3(&localPt);
        XMVECTOR w = XMVector3TransformCoord(v, rootWorld);
        XMVECTOR clip = XMVector3TransformCoord(w, vp);
        XMFLOAT3 ndc;
        XMStoreFloat3(&ndc, clip);
        return ImVec2((ndc.x * 0.5f + 0.5f) * W,
            (1.0f - (ndc.y * 0.5f + 0.5f)) * H);
        };

    // -- Рисуем рёбра AABB (12 линий) -----------------------------------------
    static const int edges[12][2] = {
        {0,1},{2,3},{4,5},{6,7},   // по X
        {0,2},{1,3},{4,6},{5,7},   // по Y
        {0,4},{1,5},{2,6},{3,7}    // по Z
    };
    for (auto& [a, b] : edges)
    {
        ImVec2 pa = projectPoint(getCornerLocal(a));
        ImVec2 pb = projectPoint(getCornerLocal(b));
        dl->AddLine(pa, pb, IM_COL32(80, 200, 120, 160), 1.2f);
    }

    // -- Ручки углов -----------------------------------------------------------
    const float HANDLE_R = 7.0f;   // радиус ручки (px)
    const float HANDLE_HIT = 10.0f;  // радиус hit-zone
    ImVec2 mouse = io.MousePos;

    // Завершаем drag по отпусканию ЛКМ
    if (m_editorUI.m_cornerDragActive && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        m_editorUI.m_cornerDragActive = false;
        m_editorUI.m_dragCornerIndex = -1;
    }

    // Обновляем drag
    if (m_editorUI.m_cornerDragActive && m_editorUI.m_dragCornerIndex >= 0)
    {
        int idx = m_editorUI.m_dragCornerIndex;

        // Нужно перевести перемещение мыши обратно в локальное пространство.
        // Используем простой подход: находим ближайшую точку луча к исходному углу.
        CameraClass::Ray ray = m_camera->CreatePickingRay(
            (int)mouse.x, (int)mouse.y,
            (int)W, (int)H, view, proj);

        // Исходный угол в мировых координатах
        XMFLOAT3 origLocal = getCornerLocal(idx);
        XMVECTOR origWorld = XMVector3TransformCoord(XMLoadFloat3(&origLocal), rootWorld);
        XMFLOAT3 origWorldF;
        XMStoreFloat3(&origWorldF, origWorld);

        // Проецируем луч на плоскость, параллельную экрану, проходящую через угол
        XMVECTOR rayO = XMLoadFloat3(&ray.origin);
        XMVECTOR rayD = XMLoadFloat3(&ray.direction);

        // Нормаль плоскости = направление к камере (плоскость "экранная")
        XMFLOAT3 camPos = m_camera->GetPosition();
        XMVECTOR camFwd = XMVector3Normalize(
            XMVectorSubtract(origWorld, XMLoadFloat3(&camPos)));

        float denom = XMVectorGetX(XMVector3Dot(camFwd, rayD));
        XMFLOAT3 newWorldF = origWorldF;
        if (fabsf(denom) > 1e-5f)
        {
            float t = XMVectorGetX(XMVector3Dot(
                XMVectorSubtract(origWorld, rayO), camFwd)) / denom;
            XMVECTOR hitWorld = XMVectorAdd(rayO, XMVectorScale(rayD, t));

            // Переводим в локальное пространство отсека
            XMMATRIX rootWorldInv = XMMatrixInverse(nullptr, rootWorld);
            XMVECTOR hitLocal = XMVector3TransformCoord(hitWorld, rootWorldInv);
            XMFLOAT3 hitLocalF;
            XMStoreFloat3(&hitLocalF, hitLocal);

            // Обновляем только соответствующую грань (по битам индекса)
            XMFLOAT3 newMin = m_editorUI.m_dragCornerStartMin;
            XMFLOAT3 newMax = m_editorUI.m_dragCornerStartMax;

            auto clampFace = [](float val, float other, bool isMax) -> float {
                // Не даём граням пересекаться (мин. размер 0.2)
                if (isMax) return fmaxf(val, other + 0.2f);
                else       return fminf(val, other - 0.2f);
                };

            if (idx & 1) newMax.x = clampFace(hitLocalF.x, newMin.x, true);
            else         newMin.x = clampFace(hitLocalF.x, newMax.x, false);

            if (idx & 2) newMax.y = clampFace(hitLocalF.y, newMin.y, true);
            else         newMin.y = clampFace(hitLocalF.y, newMax.y, false);

            if (idx & 4) newMax.z = clampFace(hitLocalF.z, newMin.z, true);
            else         newMin.z = clampFace(hitLocalF.z, newMax.z, false);

            comp->localMin = newMin;
            comp->localMax = newMax;
            comp->RecalculateVolume();

            // Синхронизируем кэш EditorUI
            m_editorUI.UpdateCacheFromCompartment_Public(comp);
        }
    }

    // Рисуем 8 ручек + начинаем drag
    for (int i = 0; i < 8; ++i)
    {
        ImVec2 screenPt = projectPoint(getCornerLocal(i));

        float dx = mouse.x - screenPt.x;
        float dy = mouse.y - screenPt.y;
        float dist = sqrtf(dx * dx + dy * dy);

        bool hovered = (dist < HANDLE_HIT) && !m_editorUI.m_cornerDragActive;
        bool active = (m_editorUI.m_dragCornerIndex == i && m_editorUI.m_cornerDragActive);

        // Начало drag
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_editorUI.m_cornerDragActive = true;
            m_editorUI.m_dragCornerIndex = i;
            m_editorUI.m_dragCornerStartMin = comp->localMin;
            m_editorUI.m_dragCornerStartMax = comp->localMax;
        }

        // Цвет: белый=обычный, жёлтый=hover, оранжевый=active
        ImU32 col = active ? IM_COL32(255, 140, 0, 255) :
            hovered ? IM_COL32(255, 240, 80, 255) :
            IM_COL32(220, 220, 220, 210);

        dl->AddCircleFilled(screenPt, HANDLE_R, col);
        dl->AddCircle(screenPt, HANDLE_R + 1.0f, IM_COL32(0, 0, 0, 180), 0, 1.5f);

        // Подсказка при наведении
        if (hovered)
        {
            const char* axisLabels[8] = {
                "-X-Y-Z", "+X-Y-Z", "-X+Y-Z", "+X+Y-Z",
                "-X-Y+Z", "+X-Y+Z", "-X+Y+Z", "+X+Y+Z"
            };
            dl->AddRectFilled(
                ImVec2(screenPt.x + 12, screenPt.y - 10),
                ImVec2(screenPt.x + 12 + 60, screenPt.y + 8),
                IM_COL32(30, 30, 30, 200), 3.0f);
            dl->AddText(ImVec2(screenPt.x + 14, screenPt.y - 8),
                IM_COL32(255, 255, 255, 255), axisLabels[i]);
        }
    }
}



void ApplicationClass::RenderCompoundCornerHandles()
{
    if (!m_editorUI.IsCornerEditActive()) return;

    auto& registry = m_sceneManager.GetECSRegistry();
    Entity entity = m_editorUI.GetCornerEditEntity();
    int    elemIdx = m_editorUI.GetCornerEditElemIndex();

    auto* rb = registry.GetComponent<RigidBodyComponent>(entity);
    if (!rb || elemIdx < 0 || elemIdx >= (int)rb->compoundElements.size()) return;

    auto& elem = rb->compoundElements[elemIdx];
    if (elem.type != RigidBodyComponent::CompoundElement::Box) return;

    auto* transform = registry.GetComponent<TransformComponent>(entity);
    if (!transform) return;

    XMMATRIX worldMat = transform->GetWorldMatrix();
    XMMATRIX view, proj;
    m_camera->GetViewMatrix(view);
    m_direct3D->GetProjectionMatrix(proj);
    XMMATRIX vp = view * proj;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x;
    const float H = io.DisplaySize.y;
    ImVec2      mouse = io.MousePos;

    // -- Текущие границы бокса -------------------------------------------------
    XMFLOAT3 bMin = {
        elem.localPosition.x + elem.boxOffsetMin.x,
        elem.localPosition.y + elem.boxOffsetMin.y,
        elem.localPosition.z + elem.boxOffsetMin.z
    };
    XMFLOAT3 bMax = {
        elem.localPosition.x + elem.boxOffsetMax.x,
        elem.localPosition.y + elem.boxOffsetMax.y,
        elem.localPosition.z + elem.boxOffsetMax.z
    };
    XMFLOAT3 bCen = {
        (bMin.x + bMax.x) * 0.5f,
        (bMin.y + bMax.y) * 0.5f,
        (bMin.z + bMax.z) * 0.5f
    };

    auto projectPt = [&](const XMFLOAT3& local) -> ImVec2 {
        XMVECTOR w = XMVector3TransformCoord(XMLoadFloat3(&local), worldMat);
        XMVECTOR clip = XMVector3TransformCoord(w, vp);
        XMFLOAT3 ndc;
        XMStoreFloat3(&ndc, clip);
        return ImVec2((ndc.x * 0.5f + 0.5f) * W,
            (ndc.y * -0.5f + 0.5f) * H);
        };

    // -- 8 угловых точек -------------------------------------------------------
    auto getCorner = [&](int idx) -> XMFLOAT3 {
        return {
            (idx & 1) ? bMax.x : bMin.x,
            (idx & 2) ? bMax.y : bMin.y,
            (idx & 4) ? bMax.z : bMin.z
        };
        };

    // -- 6 граневых точек (центр каждой грани) — двигают ТОЛЬКО одну ось -------
    // Индексы 8..13: 8=-X, 9=+X, 10=-Y, 11=+Y, 12=-Z, 13=+Z
    auto getFacePoint = [&](int faceIdx) -> XMFLOAT3 {
        switch (faceIdx) {
        case  8: return { bMin.x, bCen.y, bCen.z }; // -X грань
        case  9: return { bMax.x, bCen.y, bCen.z }; // +X грань
        case 10: return { bCen.x, bMin.y, bCen.z }; // -Y грань
        case 11: return { bCen.x, bMax.y, bCen.z }; // +Y грань
        case 12: return { bCen.x, bCen.y, bMin.z }; // -Z грань
        default: return { bCen.x, bCen.y, bMax.z }; // +Z грань
        }
        };

    // Для граневой точки: какую ось и направление менять
    // returns {axisIndex (0=X,1=Y,2=Z), isMax}
    struct FaceInfo { int axis; bool isMax; };
    auto getFaceInfo = [](int faceIdx) -> FaceInfo {
        switch (faceIdx) {
        case  8: return { 0, false };
        case  9: return { 0, true };
        case 10: return { 1, false };
        case 11: return { 1, true };
        case 12: return { 2, false };
        default: return { 2, true };
        }
        };

    // -- Рёбра AABB ------------------------------------------------------------
    static constexpr int edges[12][2] = {
        {0,1},{2,3},{4,5},{6,7},
        {0,2},{1,3},{4,6},{5,7},
        {0,4},{1,5},{2,6},{3,7}
    };
    for (auto& [a, b] : edges)
        dl->AddLine(projectPt(getCorner(a)), projectPt(getCorner(b)),
            IM_COL32(255, 160, 30, 180), 1.5f);

    // -- Завершаем drag по отпусканию ЛКМ -------------------------------------
    if (m_editorUI.m_cornerDragActive && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        m_editorUI.m_cornerDragActive = false;
        m_editorUI.m_cornerDragIndex = -1;
        RefreshRigidBodyExternal(registry, entity, rb);
    }

    // -- Обновляем drag --------------------------------------------------------
    if (m_editorUI.m_cornerDragActive && m_editorUI.m_cornerDragIndex >= 0)
    {
        int idx = m_editorUI.m_cornerDragIndex;

        CameraClass::Ray ray = m_camera->CreatePickingRay(
            (int)mouse.x, (int)mouse.y, (int)W, (int)H, view, proj);

        // Берём точку привязки: угол или центр грани
        XMFLOAT3 anchorLocal = (idx < 8) ? getCorner(idx) : getFacePoint(idx);
        XMVECTOR anchorWorld = XMVector3TransformCoord(XMLoadFloat3(&anchorLocal), worldMat);

        XMFLOAT3 camPos = m_camera->GetPosition();
        XMVECTOR camFwd = XMVector3Normalize(
            XMVectorSubtract(anchorWorld, XMLoadFloat3(&camPos)));

        XMVECTOR rayO = XMLoadFloat3(&ray.origin);
        XMVECTOR rayD = XMLoadFloat3(&ray.direction);

        float denom = XMVectorGetX(XMVector3Dot(camFwd, rayD));
        if (fabsf(denom) > 1e-5f)
        {
            float t = XMVectorGetX(XMVector3Dot(
                XMVectorSubtract(anchorWorld, rayO), camFwd)) / denom;
            XMVECTOR hitWorld = XMVectorAdd(rayO, XMVectorScale(rayD, t));

            XMMATRIX worldInv = XMMatrixInverse(nullptr, worldMat);
            XMFLOAT3 hitLocal;
            XMStoreFloat3(&hitLocal, XMVector3TransformCoord(hitWorld, worldInv));

            XMFLOAT3 hitOffset = {
                hitLocal.x - elem.localPosition.x,
                hitLocal.y - elem.localPosition.y,
                hitLocal.z - elem.localPosition.z
            };

            XMFLOAT3 newMin = m_editorUI.m_cornerDragStartMin;
            XMFLOAT3 newMax = m_editorUI.m_cornerDragStartMax;
            constexpr float MIN_SIZE = 0.1f;

            if (idx < 8)
            {
                // -- Угловая точка: меняем все 3 оси одновременно -------------
                if (idx & 1) newMax.x = fmaxf(hitOffset.x, newMin.x + MIN_SIZE);
                else         newMin.x = fminf(hitOffset.x, newMax.x - MIN_SIZE);
                if (idx & 2) newMax.y = fmaxf(hitOffset.y, newMin.y + MIN_SIZE);
                else         newMin.y = fminf(hitOffset.y, newMax.y - MIN_SIZE);
                if (idx & 4) newMax.z = fmaxf(hitOffset.z, newMin.z + MIN_SIZE);
                else         newMin.z = fminf(hitOffset.z, newMax.z - MIN_SIZE);
            }
            else
            {
                // -- Граневая точка: меняем ТОЛЬКО одну ось -------------------
                auto [axis, isMax] = getFaceInfo(idx);
                float* pMin = (axis == 0) ? &newMin.x : (axis == 1) ? &newMin.y : &newMin.z;
                float* pMax = (axis == 0) ? &newMax.x : (axis == 1) ? &newMax.y : &newMax.z;
                float  val = (axis == 0) ? hitOffset.x : (axis == 1) ? hitOffset.y : hitOffset.z;

                if (isMax) *pMax = fmaxf(val, *pMin + MIN_SIZE);
                else       *pMin = fminf(val, *pMax - MIN_SIZE);
            }

            elem.boxOffsetMin = newMin;
            elem.boxOffsetMax = newMax;
        }
    }

    // -- Рисуем ручки ---------------------------------------------------------
    static constexpr const char* cornerLabels[8] = {
        "-X-Y-Z","+X-Y-Z","-X+Y-Z","+X+Y-Z",
        "-X-Y+Z","+X-Y+Z","-X+Y+Z","+X+Y+Z"
    };
    static constexpr const char* faceLabels[6] = {
        "-X", "+X", "-Y", "+Y", "-Z", "+Z"
    };
    // Цвета граневых ручек по осям
    static constexpr ImU32 axisColors[3] = {
        IM_COL32(220, 60,  60,  220),   // X — красный
        IM_COL32(60,  220, 60,  220),   // Y — зелёный
        IM_COL32(60,  100, 220, 220),   // Z — синий
    };

    const float CORNER_R = 6.0f;
    const float FACE_R = 8.0f;
    const float HIT_R = 11.0f;

    // 8 угловых (белые/жёлтые/оранжевые)
    for (int i = 0; i < 8; ++i)
    {
        ImVec2 sp = projectPt(getCorner(i));
        float  dx = mouse.x - sp.x;
        float  dy = mouse.y - sp.y;
        bool hovered = (sqrtf(dx * dx + dy * dy) < HIT_R) && !m_editorUI.m_cornerDragActive;
        bool active = (m_editorUI.m_cornerDragIndex == i && m_editorUI.m_cornerDragActive);

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_editorUI.m_cornerDragActive = true;
            m_editorUI.m_cornerDragIndex = i;
            m_editorUI.m_cornerDragStartMin = elem.boxOffsetMin;
            m_editorUI.m_cornerDragStartMax = elem.boxOffsetMax;
        }

        ImU32 col = active ? IM_COL32(255, 120, 0, 255) :
            hovered ? IM_COL32(255, 240, 80, 255) :
            IM_COL32(220, 220, 220, 200);

        dl->AddCircleFilled(sp, CORNER_R, col);
        dl->AddCircle(sp, CORNER_R + 1.5f, IM_COL32(0, 0, 0, 160), 0, 1.5f);

        if (hovered) {
            ImVec2 tp = ImVec2(sp.x + 12.f, sp.y - 9.f);
            dl->AddRectFilled(tp, ImVec2(tp.x + 62.f, tp.y + 17.f), IM_COL32(20, 20, 20, 210), 3.f);
            dl->AddText(ImVec2(tp.x + 3.f, tp.y + 2.f), IM_COL32(255, 255, 255, 255), cornerLabels[i]);
        }
    }

    // 6 граневых (цветные по осям — двигают ТОЛЬКО одну грань)
    for (int i = 8; i < 14; ++i)
    {
        ImVec2 sp = projectPt(getFacePoint(i));
        float  dx = mouse.x - sp.x;
        float  dy = mouse.y - sp.y;
        bool hovered = (sqrtf(dx * dx + dy * dy) < HIT_R) && !m_editorUI.m_cornerDragActive;
        bool active = (m_editorUI.m_cornerDragIndex == i && m_editorUI.m_cornerDragActive);

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_editorUI.m_cornerDragActive = true;
            m_editorUI.m_cornerDragIndex = i;
            m_editorUI.m_cornerDragStartMin = elem.boxOffsetMin;
            m_editorUI.m_cornerDragStartMax = elem.boxOffsetMax;
        }

        auto [axis, isMax] = getFaceInfo(i);
        ImU32 baseCol = axisColors[axis];
        ImU32 col = active ? IM_COL32(255, 240, 80, 255) :
            hovered ? IM_COL32(255, 255, 150, 255) :
            baseCol;

        // Граневые точки — ромб, чтобы отличались от угловых
        dl->AddCircleFilled(sp, FACE_R, col);
        dl->AddCircle(sp, FACE_R + 1.5f, IM_COL32(0, 0, 0, 180), 0, 2.0f);

        if (hovered) {
            ImVec2 tp = ImVec2(sp.x + 12.f, sp.y - 9.f);
            dl->AddRectFilled(tp, ImVec2(tp.x + 32.f, tp.y + 17.f), IM_COL32(20, 20, 20, 210), 3.f);
            dl->AddText(ImVec2(tp.x + 3.f, tp.y + 2.f), IM_COL32(255, 255, 255, 255), faceLabels[i - 8]);
        }
    }
}

void ApplicationClass::RefreshRigidBodyExternal(ECSRegistry& registry, Entity entity, RigidBodyComponent* rb)
{
    if (!rb || !rb->body) return;

    // Удаляем старое тело из мира
    auto world = PhysicsWorld::Get().GetWorld();
    world->removeRigidBody(rb->body);

    // Удаляем shape и motion state
    delete rb->body->getMotionState();
    btCollisionShape* oldShape = rb->body->getCollisionShape();
    delete rb->body;
    rb->body = nullptr;
    if (oldShape) delete oldShape;

    // Пересоздаём
    PhysicsSystem::CreateRigidBody(registry, entity);
}

void ApplicationClass::UpdateCameraControlMode()
{
    bool imguiWantsMouse =
        m_editorUI.WantCaptureMouse() ||
        ImGuizmo::IsOver() ||
        ImGuizmo::IsUsing();

    m_cameraController.UpdateModeToggle(imguiWantsMouse);

    if (imguiWantsMouse)
    {
        m_cameraController.ReleaseMouseCapture();
    }
}
#include "WeaponGameQA.inl"
#include "NpcBattleQA.inl"
