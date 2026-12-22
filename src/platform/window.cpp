#include <orosmo/platform/window.hpp>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <orosmo/platform/input_manager.hpp>
#include <orosmo/core/profiler.hpp>
#include <orosmo/core/log.hpp>
#include <orosmo/core/paths.hpp>

#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#endif

// Fenêtre : ne connaît aucune API graphique. Le graphique s'y accroche de l'extérieur : l'appelant fournit un rappel qui pose les
// attributs de contexte avant la création (`init`), puis le RHI adopte la fenêtre (`SurfaceDesc::nativeWindow`) et la présente.
#ifdef DEBUG
#define WINDOW_CHECK_ERRORS(context)                                                                                                       \
    do                                                                                                                                     \
    {                                                                                                                                      \
        const char *glfwErrorDescription = nullptr;                                                                                        \
        if (const int glfwErrorCode = glfwGetError(&glfwErrorDescription); glfwErrorCode != GLFW_NO_ERROR)                                 \
            LOG_ERROR(glfwErrorCode, context, ": ", glfwErrorDescription != nullptr ? glfwErrorDescription : "");                          \
    } while (false)
#else
#define WINDOW_CHECK_ERRORS(context) ((void)0)
#endif

namespace orosmo::platform
{

namespace
{
GLFWwindow *native(void *handle) { return static_cast<GLFWwindow *>(handle); }

// Fenêtres natives créées par une Window (framebufferSizeOf, cursorPositionOf) : le pointeur utilisateur de GLFW pourrait
// appartenir à un autre code, cette table ne contient que les nôtres. Fil principal seulement (comme GLFW).
std::unordered_map<void *, Window *> &owners()
{
    static std::unordered_map<void *, Window *> table;
    return table;
}
// Wayland ne donne ni ne laisse choisir la position d'une fenêtre (GLFW 3.4 et plus : erreur GLFW_FEATURE_UNAVAILABLE).
bool platformHasWindowPosition()
{
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
    return glfwGetPlatform() != GLFW_PLATFORM_WAYLAND;
#else
    return true;
#endif
}

// Initialise GLFW une fois : rappel d'erreur journalisé (reprend celui de l'ancien backend OpenGL).
bool initializeGlfw()
{
    static const bool initialized = []()
    {
#ifdef _WIN32
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOALIGNMENTFAULTEXCEPT | SEM_NOOPENFILEERRORBOX);
#endif
        glfwSetErrorCallback([](int errorCode, const char *description) { LOG_ERROR(errorCode, "GLFW Error: ", description); });
        if (!glfwInit())
        {
            LOG_ERROR(-1, "Failed to initialize GLFW"); // A75.8 : Window::init renvoie kUnsupported (LOG_FATAL quittait le processus)
            return false;
        }
        return true;
    }();
    return initialized;
}
} // namespace

void preferX11Platform() noexcept
{
#if defined(__linux__) && (GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4))
    glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_X11);
#endif
}

Window::Window()
{
    this->window = nullptr;
    this->inputManager = nullptr;
    this->parameters.title = "Window";
    this->parameters.width = 800;
    this->parameters.height = 600;
    this->parameters.posX = 100;
    this->parameters.posY = 100;
    this->parameters.maxFPS = 0;
    this->parameters.vsync = false;
#ifdef DEBUG
    this->parameters.windowState = WindowState::kWindowed;
#else
    this->parameters.windowState = WindowState::kFullscreen;
#endif // DEBUG
    this->parameters.clearColor = glm::vec4(0.07f, 0.13f, 0.17f, 1.0f);
    this->parameters.trueEveryms = 500;
    this->lastTime = this->fpsCounter.getLastTime();

    // Windowed
    this->parameters.windowedWidth = this->parameters.width;
    this->parameters.windowedHeight = this->parameters.height;
    this->parameters.windowedPosX = this->parameters.posX;
    this->parameters.windowedPosY = this->parameters.posY;
}

Window::Window(std::string title, int width, int height) : Window()
{
    this->parameters.title = std::move(title);
    this->parameters.width = width;
    this->parameters.height = height;
    this->parameters.windowedWidth = width;
    this->parameters.windowedHeight = height;
}

Window::Window(std::string title, int width, int height, WindowState windowState) : Window(std::move(title), width, height)
{
    this->parameters.windowState = windowState;
}

Window::Window(WindowParameters parameters) : Window()
{
    this->parameters = std::move(parameters);
    this->parameters.windowedWidth = this->parameters.width;
    this->parameters.windowedHeight = this->parameters.height;
    this->parameters.windowedPosX = this->parameters.posX;
    this->parameters.windowedPosY = this->parameters.posY;
}

Window::~Window() { this->close(); }

Window::Window(Window &&other) noexcept { this->swap(other); }

Window &Window::operator=(Window &&other) noexcept
{
    if (this != &other)
    {
        this->close();
        this->swap(other);
    }
    return *this;
}

void Window::swap(Window &other) noexcept
{
    std::swap(this->window, other.window);
    std::swap(this->parameters, other.parameters);
    std::swap(this->inputManager, other.inputManager);
    std::swap(this->fpsCounter, other.fpsCounter);
    std::swap(this->lastTime, other.lastTime);
    std::swap(this->framebufferWidth, other.framebufferWidth);
    std::swap(this->framebufferHeight, other.framebufferHeight);
    std::swap(this->cursorPosition, other.cursorPosition);
    std::swap(this->cursorModeValue, other.cursorModeValue);
    // Les rappels de GLFW retrouvent l'objet par le pointeur utilisateur : il suit la fenêtre native.
    if (this->window)
    {
        glfwSetWindowUserPointer(native(this->window), this);
        owners()[this->window] = this;
    }
    if (other.window)
    {
        glfwSetWindowUserPointer(native(other.window), &other);
        owners()[other.window] = &other;
    }
}

orosmo::core::Result<> Window::init(const std::function<void()> &beforeCreate)
{
    using orosmo::core::ErrorCode;
    using orosmo::core::makeError;
    if (this->window)
    {
        return makeError(ErrorCode::kAlreadyExists, "Window::init: the window is already created");
    }
    if (this->parameters.width <= 0 || this->parameters.height <= 0)
    {
        return makeError(ErrorCode::kInvalidArgument, "Window::init: invalid size " + std::to_string(this->parameters.width) + "x" +
                                                          std::to_string(this->parameters.height));
    }
    if (!initializeGlfw())
    {
        return makeError(ErrorCode::kUnsupported, "Window::init: GLFW could not be initialized (no display?)");
    }
    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_CENTER_CURSOR, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_TRUE);
    glfwWindowHint(GLFW_AUTO_ICONIFY, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_TRUE);
    if (beforeCreate)
    {
        beforeCreate(); // attributs de contexte du graphique (RHI : prepareWindowHints)
    }

    this->window = glfwCreateWindow(this->parameters.width, this->parameters.height, this->parameters.title.c_str(), nullptr, nullptr);
    if (!this->window)
    {
        LOG_ERROR(1, "Failed to create GLFW window");
        return makeError(ErrorCode::kUnsupported, "Window::init: GLFW could not create the window (no display, or context unavailable?)");
    }
    this->cursorModeValue = -1; // nouvelle fenêtre : le premier setCursorMode la configure

    if (platformHasWindowPosition())
    {
        glfwGetWindowPos(native(this->window), &this->parameters.posX, &this->parameters.posY);
        WINDOW_CHECK_ERRORS("glfwGetWindowPos");
    }

    glfwSetWindowUserPointer(native(this->window), this);
    WINDOW_CHECK_ERRORS("glfwSetWindowUserPointer");

    owners()[this->window] = this;
    this->setupCallbacks();
    this->refreshCachedState();

    this->changeWindowState(this->parameters.windowState);
    this->inputManager = &InputManager::getInstance(this->window);

    return {};
}

InputManager &Window::input() const { return InputManager::getInstance(this->window); }

void Window::close()
{
    if (!this->window)
    {
        return;
    }

    this->clearCallbacks();
    owners().erase(this->window);

    InputManager::removeInstance(this->window);
    this->inputManager = nullptr;

    glfwDestroyWindow(native(this->window));
    this->window = nullptr;

#ifdef _WIN32
    ShowWindow(FindWindowA("Shell_TrayWnd", nullptr), SW_SHOW);
#endif
}

void Window::terminate() { glfwTerminate(); }

bool Window::shouldClose() const { return this->window == nullptr || glfwWindowShouldClose(native(this->window)) != 0; }

void Window::requestClose()
{
    if (this->window)
    {
        glfwSetWindowShouldClose(native(this->window), GLFW_TRUE);
    }
}

void Window::getFramebufferSize(int &width, int &height) const
{
    width = this->window ? this->framebufferWidth : this->parameters.width;
    height = this->window ? this->framebufferHeight : this->parameters.height;
}

void Window::refreshCachedState()
{
    if (!this->window)
    {
        return;
    }
    glfwGetFramebufferSize(native(this->window), &this->framebufferWidth, &this->framebufferHeight);
    glfwGetCursorPos(native(this->window), &this->cursorPosition.x, &this->cursorPosition.y);
}

glm::vec2 Window::getContentScale() const
{
    float x = 1.0f;
    float y = 1.0f;
    if (this->window)
    {
        glfwGetWindowContentScale(native(this->window), &x, &y);
    }
    return {x, y};
}

void Window::setCursorMode(CursorMode mode)
{
    if (!this->window)
    {
        return;
    }
    const int value = mode == CursorMode::kHidden     ? GLFW_CURSOR_HIDDEN
                      : mode == CursorMode::kDisabled ? GLFW_CURSOR_DISABLED
                                                      : GLFW_CURSOR_NORMAL;
    if (value == this->cursorModeValue)
    {
        return; // appelé à chaque image par les contrôleurs : rien à faire
    }
    glfwSetInputMode(native(this->window), GLFW_CURSOR, value);
    this->cursorModeValue = value;
    // Entrer dans le mode « désactivé » ou en sortir déplace le curseur sans rappel : la position est relue.
    glfwGetCursorPos(native(this->window), &this->cursorPosition.x, &this->cursorPosition.y);
}

std::string Window::getClipboardText() const
{
    if (!this->window)
        return {};
    const char *text = glfwGetClipboardString(native(this->window));
    return text != nullptr ? std::string(text) : std::string();
}

void Window::setClipboardText(const std::string &text) const
{
    if (this->window)
        glfwSetClipboardString(native(this->window), text.c_str());
}

glm::dvec2 Window::getCursorPosition() const { return this->window ? this->cursorPosition : glm::dvec2{0.0, 0.0}; }

void Window::setCursorPosition(glm::dvec2 position)
{
    if (this->window)
    {
        glfwSetCursorPos(native(this->window), position.x, position.y);
        // GLFW ne rappelle pas pour un déplacement demandé par le programme, et l'ignore sans erreur sans le focus : la position
        // réellement appliquée est relue.
        glfwGetCursorPos(native(this->window), &this->cursorPosition.x, &this->cursorPosition.y);
    }
}

bool Window::pollEvents()
{
    if (!this->window || !this->inputManager)
    {
        return false;
    }
    glfwPollEvents();
    this->inputManager->update();
    return true;
}

bool Window::newFrame()
{
    if (!this->window || !this->inputManager)
    {
        return false; // jamais créée ou fermée : rien à lire (pollEvents)
    }
    // Clés du Profiler calculées une fois (pas de std::string ni de recherche de table à chaque image).
    static const orosmo::core::Profiler::Key pollEventsKey = orosmo::core::Profiler::MakeKey("PollEvents");
    static const orosmo::core::Profiler::Key healthCheckKey = orosmo::core::Profiler::MakeKey("HealthCheck");
    orosmo::core::Profiler::Profile(pollEventsKey, &glfwPollEvents);
    orosmo::core::Profiler::Process();
    this->inputManager->update();

    if (!orosmo::core::Profiler::Profile(healthCheckKey, &Window::isWindowHealthy, this))
    {
        LOG_WARNING("Window is not healthy");
        return false;
    }

    this->fpsCounter.newFrame(this->parameters.maxFPS);

    if (this->parameters.trueEveryms == 0)
    {
        this->fpsCounter.updateStat();
        return true;
    }

    auto now = this->fpsCounter.getTime();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - this->lastTime).count();
    if (elapsed >= static_cast<long long>(this->parameters.trueEveryms))
    {
        this->fpsCounter.updateStat();
        this->lastTime = now;
    }

    return true;
}

///////////////////////////////////////////////////////////////////////////////////////////
//////////////////////////////// Window state functions ///////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////

void Window::changeWindowState(WindowState state)
{
    switch (state)
    {
        case WindowState::kFullscreen:
        case WindowState::kFullscreenUnfocused:
            this->activateFullscreen();
            break;
        case WindowState::kBorderless:
            this->activateBorderless();
            break;
        case WindowState::kWindowed:
        default:
            this->activateWindowed();
            break;
    }
}

void Window::toggleFullscreen()
{
    if (this->parameters.windowState == WindowState::kFullscreen || this->parameters.windowState == WindowState::kFullscreenUnfocused)
    {
        this->activateWindowed();
    }
    else
    {
        this->activateFullscreen();
    }
}

void Window::toggleBorderless()
{
    if (this->parameters.windowState == WindowState::kBorderless)
    {
        this->activateWindowed();
    }
    else
    {
        this->activateBorderless();
    }
}

void Window::activateFullscreen()
{
    if (this->parameters.windowState == WindowState::kFullscreen)
    {
        return;
    }

    if (!isWindowHealthy())
    {
        LOG_WARNING("Window not healthy, skipping fullscreen toggle");
        return;
    }

    if (this->parameters.windowState == WindowState::kWindowed)
    {
        this->saveWindowedParameters();
    }

    // Get primary monitor
    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    if (!monitor)
    {
        LOG_ERROR(1, "Failed to get primary monitor");
        return;
    }

    // Get monitor's video mode
    const GLFWvidmode *mode = glfwGetVideoMode(monitor);
    if (!mode)
    {
        LOG_ERROR(1, "Failed to get video mode");
        return;
    }

    // Switch to fullscreen
    glfwSetWindowMonitor(native(this->window), monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    WINDOW_CHECK_ERRORS("glfwSetWindowMonitor");

    // update internal parameters
    this->parameters.width = mode->width;
    this->parameters.height = mode->height;
    this->parameters.windowState = WindowState::kFullscreen;

    postWindowStateChange();
    LOG_DEBUG("Switched to fullscreen: ", mode->width, "x", mode->height, " @ ", mode->refreshRate, "Hz");
}

void Window::activateWindowed()
{
    if (this->parameters.windowState == WindowState::kWindowed)
    {
        return;
    }

    if (!isWindowHealthy())
    {
        LOG_WARNING("Window not healthy, skipping windowed toggle");
        return;
    }

#ifdef _WIN32
    ShowWindow(FindWindowA("Shell_TrayWnd", nullptr), SW_SHOW);
#endif

    glfwSetWindowMonitor(native(this->window), nullptr, this->parameters.windowedPosX, this->parameters.windowedPosY,
                         this->parameters.windowedWidth, this->parameters.windowedHeight, GLFW_DONT_CARE);
    WINDOW_CHECK_ERRORS("glfwSetWindowMonitor");
    glfwSetWindowAttrib(native(this->window), GLFW_DECORATED, GLFW_TRUE);
    WINDOW_CHECK_ERRORS("glfwSetWindowAttrib");

    // update internal parameters
    this->parameters.width = this->parameters.windowedWidth;
    this->parameters.height = this->parameters.windowedHeight;
    this->parameters.windowState = WindowState::kWindowed;

    postWindowStateChange();
    LOG_DEBUG("Switched to windowed: ", this->parameters.windowedWidth, "x", this->parameters.windowedHeight);
}

void Window::activateBorderless()
{
    if (this->parameters.windowState == WindowState::kBorderless)
    {
        return;
    }
    if (!isWindowHealthy())
    {
        LOG_WARNING("Window not healthy, skipping borderless toggle");
        return;
    }

    if (this->parameters.windowState == WindowState::kWindowed)
    {
        saveWindowedParameters();
    }

    // Get primary monitor
    GLFWmonitor *monitor = glfwGetPrimaryMonitor();
    if (!monitor)
    {
        LOG_ERROR(1, "Failed to get primary monitor");
        return;
    }

    // Get monitor's video mode
    const GLFWvidmode *mode = glfwGetVideoMode(monitor);
    if (!mode)
    {
        LOG_ERROR(1, "Failed to get video mode");
        return;
    }

    int width = mode->width;
    int height = mode->height + 1;

    // On Windows, we need to hide the taskbar
#ifdef _WIN32
    ShowWindow(FindWindowA("Shell_TrayWnd", nullptr), SW_HIDE);
#endif

    glfwSetWindowAttrib(native(this->window), GLFW_DECORATED, GLFW_FALSE);
    WINDOW_CHECK_ERRORS("glfwSetWindowAttrib");
    glfwSetWindowMonitor(native(this->window), nullptr, 0, 0, width, height, GLFW_DONT_CARE);
    WINDOW_CHECK_ERRORS("glfwSetWindowMonitor");

    // update internal parameters
    this->parameters.width = width;
    this->parameters.height = height;
    this->parameters.windowState = WindowState::kBorderless;

    postWindowStateChange();
    LOG_DEBUG("Switched to borderless: ", width, "x", height);
}

void Window::saveWindowedParameters()
{
    if (!this->window)
    {
        return;
    }

    glfwGetWindowSize(native(this->window), &this->parameters.windowedWidth, &this->parameters.windowedHeight);
    WINDOW_CHECK_ERRORS("glfwGetWindowSize");
    if (platformHasWindowPosition())
    {
        glfwGetWindowPos(native(this->window), &this->parameters.windowedPosX, &this->parameters.windowedPosY);
        WINDOW_CHECK_ERRORS("glfwGetWindowPos");
    }
}

void Window::postWindowStateChange()
{
    // Rien à reconfigurer côté graphique : le RHI relit la taille gardée ici au début de chaque image. Elle est relue tout de
    // suite (le rappel de GLFW peut n'arriver qu'au prochain glfwPollEvents).
    this->refreshCachedState();
}

///////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////        CALLBACK        ///////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////

void Window::setupCallbacks()
{
    // Callback pour gérer la perte de focus (peut aider avec la touche Windows)
    glfwSetWindowFocusCallback(native(this->window),
                               [](GLFWwindow *window, int focused)
                               {
                                   try
                                   {
                                       Window *windowObj = static_cast<Window *>(glfwGetWindowUserPointer(window));
                                       if (!windowObj)
                                       {
                                           return;
                                       }
                                       windowObj->callbackFocus(focused);
                                   }
                                   catch (...)
                                   {
                                       // Ignorer les erreurs dans ce callback
                                   }
                               });

    glfwSetWindowSizeCallback(native(this->window),
                              [](GLFWwindow *window, int width, int height)
                              {
                                  try
                                  {
                                      Window *windowObj = static_cast<Window *>(glfwGetWindowUserPointer(window));
                                      if (!windowObj)
                                      {
                                          return;
                                      }
                                      windowObj->callbackResize(width, height);
                                  }
                                  catch (...)
                                  {
                                      // Ignorer les erreurs dans ce callback
                                  }
                              });

    // Taille du tampon d'image et curseur : gardés ici, lus sans aller-retour avec le serveur d'affichage.
    glfwSetFramebufferSizeCallback(native(this->window),
                                   [](GLFWwindow *window, int width, int height)
                                   {
                                       if (Window *windowObj = static_cast<Window *>(glfwGetWindowUserPointer(window)))
                                       {
                                           windowObj->framebufferWidth = width;
                                           windowObj->framebufferHeight = height;
                                       }
                                   });
    glfwSetCursorPosCallback(native(this->window),
                             [](GLFWwindow *window, double x, double y)
                             {
                                 if (Window *windowObj = static_cast<Window *>(glfwGetWindowUserPointer(window)))
                                 {
                                     windowObj->cursorPosition = {x, y};
                                 }
                             });

    glfwSetWindowPosCallback(native(this->window),
                             [](GLFWwindow *window, int x, int y)
                             {
                                 try
                                 {
                                     Window *windowObj = static_cast<Window *>(glfwGetWindowUserPointer(window));
                                     if (!windowObj)
                                     {
                                         return;
                                     }
                                     windowObj->callbackPosition(x, y);
                                 }
                                 catch (...)
                                 {
                                     // Ignorer les erreurs dans ce callback
                                 }
                             });
}

void Window::callbackResize(int width, int height)
{
    this->parameters.width = width;
    this->parameters.height = height;
}

void Window::callbackPosition(int x, int y)
{
    this->parameters.posX = x;
    this->parameters.posY = y;
}

void Window::callbackFocus(int focused)
{
    (void)focused;

    LOG_DEBUGGING("Window focus changed");

#ifdef _WIN32
    if (this->parameters.windowState == WindowState::kBorderless)
    {
        ShowWindow(FindWindowA("Shell_TrayWnd", nullptr), SW_HIDE);
    }
    else
    {
        ShowWindow(FindWindowA("Shell_TrayWnd", nullptr), SW_SHOW);
    }
#endif
}

void Window::clearCallbacks()
{
    glfwSetWindowFocusCallback(native(this->window), nullptr);
    glfwSetWindowSizeCallback(native(this->window), nullptr);
    glfwSetWindowPosCallback(native(this->window), nullptr);
    glfwSetKeyCallback(native(this->window), nullptr);
    glfwSetFramebufferSizeCallback(native(this->window), nullptr);
    glfwSetCursorPosCallback(native(this->window), nullptr);
    glfwSetWindowIconifyCallback(native(this->window), nullptr);
    glfwSetWindowMaximizeCallback(native(this->window), nullptr);
    glfwSetWindowCloseCallback(native(this->window), nullptr);
}

// Fonction pour vérifier l'état de la fenêtre
bool Window::isWindowHealthy() const
{
    if (!this->window)
    {
        return false;
    }

    return true;
}

void framebufferSizeOf(void *nativeWindow, int &width, int &height)
{
    width = 0;
    height = 0;
    if (nativeWindow == nullptr)
    {
        return;
    }
    if (const auto found = owners().find(nativeWindow); found != owners().end())
    {
        found->second->getFramebufferSize(width, height);
        return;
    }
    glfwGetFramebufferSize(native(nativeWindow), &width, &height);
}

glm::dvec2 cursorPositionOf(void *nativeWindow)
{
    glm::dvec2 position{0.0, 0.0};
    if (nativeWindow == nullptr)
    {
        return position;
    }
    if (const auto found = owners().find(nativeWindow); found != owners().end())
    {
        return found->second->getCursorPosition();
    }
    glfwGetCursorPos(native(nativeWindow), &position.x, &position.y);
    return position;
}

} // namespace orosmo::platform
