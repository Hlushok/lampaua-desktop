#include <napi.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <mpv/render_gl.h>

#if defined(_WIN32) && defined(LAMPAUA_GPU_TEST)
namespace lampaua { void RegisterD3d11TestProducer(Napi::Env env, Napi::Object exports); }
#endif

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOSurface/IOSurface.h>
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <dlfcn.h>
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <GL/gl.h>
#include "d3d11_player.h"
#include "d3d11_napi.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

#ifdef _WIN32
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#endif
#ifndef GL_COLOR_ATTACHMENT0
#define GL_COLOR_ATTACHMENT0 0x8CE0
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef WGL_ACCESS_WRITE_DISCARD_NV
#define WGL_ACCESS_WRITE_DISCARD_NV 0x0002
#endif

using PFNGLGENFRAMEBUFFERSPROC = void (APIENTRY*)(GLsizei, GLuint*);
using PFNGLBINDFRAMEBUFFERPROC = void (APIENTRY*)(GLenum, GLuint);
using PFNGLFRAMEBUFFERTEXTURE2DPROC = void (APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
using PFNGLCHECKFRAMEBUFFERSTATUSPROC = GLenum (APIENTRY*)(GLenum);
using PFNGLDELETEFRAMEBUFFERSPROC = void (APIENTRY*)(GLsizei, const GLuint*);
using PFNWGLDXOPENDEVICENVPROC = HANDLE (WINAPI*)(void*);
using PFNWGLDXCLOSEDEVICENVPROC = BOOL (WINAPI*)(HANDLE);
using PFNWGLDXREGISTEROBJECTNVPROC = HANDLE (WINAPI*)(HANDLE, void*, GLuint, GLenum, GLenum);
using PFNWGLDXUNREGISTEROBJECTNVPROC = BOOL (WINAPI*)(HANDLE, HANDLE);
using PFNWGLDXLOCKOBJECTSNVPROC = BOOL (WINAPI*)(HANDLE, GLint, HANDLE*);
using PFNWGLDXUNLOCKOBJECTSNVPROC = BOOL (WINAPI*)(HANDLE, GLint, HANDLE*);

LRESULT CALLBACK hidden_wnd_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  return DefWindowProc(hwnd, message, wparam, lparam);
}
#endif

std::string mpv_error_text(int code) {
  if (code >= 0) return "ok";
  const char* text = mpv_error_string(code);
  return text ? text : "unknown mpv error";
}

void throw_mpv_error(Napi::Env env, const std::string& action, int code) {
  std::ostringstream out;
  out << action << " failed: " << mpv_error_text(code) << " (" << code << ")";
  Napi::Error::New(env, out.str()).ThrowAsJavaScriptException();
}

#ifdef _WIN32
std::string hex_u32(unsigned long value) {
  std::ostringstream out;
  out << "0x" << std::hex << value;
  return out.str();
}
#endif

using MpvWakeupCallback = void (*)(void*);

#ifdef _WIN32
using MpvSetWakeupCallbackFn = void (*)(mpv_handle*, MpvWakeupCallback, void*);
using MpvSetRenderUpdateCallbackFn = void (*)(mpv_render_context*, MpvWakeupCallback, void*);

template <typename T>
T load_mpv_proc(const char* name) {
  HMODULE mpv = GetModuleHandleA("libmpv-2.dll");
  if (!mpv) mpv = GetModuleHandleA("mpv-2.dll");
  if (!mpv) mpv = LoadLibraryA("libmpv-2.dll");
  if (!mpv) mpv = LoadLibraryA("mpv-2.dll");
  return mpv ? reinterpret_cast<T>(GetProcAddress(mpv, name)) : nullptr;
}

void set_mpv_wakeup_callback(mpv_handle* handle, MpvWakeupCallback callback, void* ctx) {
  static MpvSetWakeupCallbackFn fn = load_mpv_proc<MpvSetWakeupCallbackFn>("mpv_set_wakeup_callback");
  if (fn) fn(handle, callback, ctx);
}

void set_mpv_render_update_callback(mpv_render_context* context, MpvWakeupCallback callback, void* ctx) {
  static MpvSetRenderUpdateCallbackFn fn =
    load_mpv_proc<MpvSetRenderUpdateCallbackFn>("mpv_render_context_set_update_callback");
  if (fn) fn(context, callback, ctx);
}
#else
void set_mpv_wakeup_callback(mpv_handle* handle, MpvWakeupCallback callback, void* ctx) {
  mpv_set_wakeup_callback(handle, callback, ctx);
}

void set_mpv_render_update_callback(mpv_render_context* context, MpvWakeupCallback callback, void* ctx) {
  mpv_render_context_set_update_callback(context, callback, ctx);
}
#endif

class MpvPlayer : public Napi::ObjectWrap<MpvPlayer> {
 public:
  static Napi::Object Init(Napi::Env env, Napi::Object exports) {
    Napi::Function ctor = DefineClass(env, "MpvPlayer", {
      InstanceMethod("open", &MpvPlayer::Open),
      InstanceMethod("play", &MpvPlayer::Play),
      InstanceMethod("pause", &MpvPlayer::Pause),
      InstanceMethod("stop", &MpvPlayer::Stop),
      InstanceMethod("seek", &MpvPlayer::Seek),
      InstanceMethod("setVolume", &MpvPlayer::SetVolume),
      InstanceMethod("setSpeed", &MpvPlayer::SetSpeed),
      InstanceMethod("setAudioTrack", &MpvPlayer::SetAudioTrack),
      InstanceMethod("setSubtitleTrack", &MpvPlayer::SetSubtitleTrack),
      InstanceMethod("setUpdateCallback", &MpvPlayer::SetUpdateCallback),
      InstanceMethod("setEventCallback", &MpvPlayer::SetEventCallback),
      InstanceMethod("renderFrame", &MpvPlayer::RenderFrame),
      InstanceMethod("renderSharedTexture", &MpvPlayer::RenderSharedTexture),
      InstanceMethod("pollEvents", &MpvPlayer::PollEvents),
      InstanceMethod("destroy", &MpvPlayer::Destroy),
#ifdef _WIN32
      InstanceMethod("renderD3d11Frame", &MpvPlayer::RenderD3d11Frame),
      InstanceMethod("renderPreviewFrame", &MpvPlayer::RenderPreviewFrame),
      InstanceMethod("releaseD3d11Frame", &MpvPlayer::ReleaseD3d11Frame),
      InstanceMethod("retireD3d11Playback", &MpvPlayer::RetireD3d11Playback),
#ifdef LAMPAUA_GPU_TEST
      InstanceMethod("injectD3d11Fault", &MpvPlayer::InjectD3d11Fault),
      InstanceMethod("readD3d11Marker", &MpvPlayer::ReadD3d11Marker),
#endif
#endif
    });
    exports.Set("MpvPlayer", ctor);
#ifdef _WIN32
    auto* reference = new Napi::FunctionReference(Napi::Persistent(ctor));
    env.AddCleanupHook([](Napi::FunctionReference* value) {
      lampaua::D3d11RenderThread::stop_all();
      value->Reset();
      delete value;
    }, reference);
    exports.Set("createD3d11Player", Napi::Function::New(env, CreateD3d11Player, "createD3d11Player", reference));
#endif
    return exports;
  }

  explicit MpvPlayer(const Napi::CallbackInfo& info)
      : Napi::ObjectWrap<MpvPlayer>(info) {
    Napi::Env env = info.Env();
    bool preview = false;
    double preview_start = 0;
    if (info.Length() >= 1 && info[0].IsObject()) {
      Napi::Object options = info[0].As<Napi::Object>();
      if (options.Has("mode") && options.Get("mode").IsString()) {
        mode_ = options.Get("mode").As<Napi::String>().Utf8Value();
      }
      preview = options.Has("preview") && options.Get("preview").IsBoolean() &&
          options.Get("preview").As<Napi::Boolean>().Value();
      if (preview) {
        if (!options.Has("start") || !options.Get("start").IsNumber()) {
          Napi::TypeError::New(env, "Preview requires a start time").ThrowAsJavaScriptException();
          return;
        }
        preview_start = options.Get("start").As<Napi::Number>().DoubleValue();
        if (!(preview_start >= 0 && preview_start <= 9007199254740991.0) || mode_ != "software") {
          Napi::TypeError::New(env, "Invalid preview options").ThrowAsJavaScriptException();
          return;
        }
      }
    }

    if (mode_ == "d3d11") {
#ifdef _WIN32
      if (info.Length() > 1 && info[1].IsExternal() &&
          info[1].As<Napi::External<int>>().Data() == &d3d11_factory_token_) {
        d3d11_state_ = std::make_shared<lampaua::D3d11PlayerState>();
        d3d11_callbacks_ = std::make_shared<lampaua::D3d11Callbacks>();
        return;
      }
#endif
      Napi::Error::New(env, "D3D11 requires the asynchronous createD3d11Player factory").ThrowAsJavaScriptException();
      return;
    }
    handle_ = mpv_create();
    if (!handle_) {
      Napi::Error::New(env, "mpv_create failed").ThrowAsJavaScriptException();
      return;
    }

    set_option("terminal", "no");
    set_option("config", "no");
    set_option("load-scripts", "no");
    set_option("ytdl", "no");
    set_option("access-references", "no");
    set_option("autoload-files", "no");
    set_option("load-unsafe-playlists", "no");
    set_protocol_options("demuxer-lavf-o");
    set_protocol_options("stream-lavf-o");
    set_option("msg-level", "all=warn");
    set_option("input-default-bindings", "no");
    set_option("audio-display", "no");
    set_option("sid", "no");
    set_option("pause", "yes");
    set_option("keep-open", "yes");
    if (preview) {
      // Used only inside the expendable preview utility process, never playback.
      set_option("audio", "no");
      set_option("start", std::to_string(preview_start).c_str());
      set_option("network-timeout", "5");
      set_option("demuxer-readahead-secs", "0");
      set_option("demuxer-max-bytes", "4194304");
      set_option("demuxer-max-back-bytes", "0");
      set_option("cache-pause", "no");
      set_option("vd-lavc-threads", "2");
    }
    const char* hwdec = std::getenv("MPV_HWDEC");
#ifdef _WIN32
    // The software render API needs CPU-visible frames, not zero-copy GPU frames.
    set_option("hwdec", hwdec && hwdec[0] ? hwdec : "auto-copy");
#else
    set_option("hwdec", hwdec && hwdec[0] ? hwdec : "auto-safe");
#endif
    set_option("vo", "libmpv");
    if (env.IsExceptionPending()) return;
    set_mpv_wakeup_callback(handle_, on_mpv_wakeup, this);

    int ret = mpv_initialize(handle_);
    if (ret < 0) {
      throw_mpv_error(env, "mpv_initialize", ret);
      return;
    }
    ret = mpv_request_log_messages(handle_, "error");
    if (ret < 0) {
      throw_mpv_error(env, "request error logs", ret);
      return;
    }

    observe("time-pos", MPV_FORMAT_DOUBLE);
    observe("duration", MPV_FORMAT_DOUBLE);
    observe("seekable", MPV_FORMAT_FLAG);
    observe("file-format", MPV_FORMAT_STRING);
    observe("pause", MPV_FORMAT_FLAG);
    observe("eof-reached", MPV_FORMAT_FLAG);
    observe("width", MPV_FORMAT_INT64);
    observe("height", MPV_FORMAT_INT64);
    observe("video-codec", MPV_FORMAT_STRING);
    observe("hwdec-current", MPV_FORMAT_STRING);
    observe("container-fps", MPV_FORMAT_DOUBLE);
    observe("audio-codec", MPV_FORMAT_STRING);
    observe("current-ao", MPV_FORMAT_STRING);
    observe("volume", MPV_FORMAT_DOUBLE);
    observe("speed", MPV_FORMAT_DOUBLE);
    observe("track-list", MPV_FORMAT_NODE);
    observe("aid", MPV_FORMAT_STRING);
    observe("sid", MPV_FORMAT_STRING);
    observe("demuxer-cache-duration", MPV_FORMAT_DOUBLE);
    observe("paused-for-cache", MPV_FORMAT_FLAG);

    if (mode_ == "shared-texture") {
#if defined(__APPLE__)
      if (!init_gl()) {
        Napi::Error::New(env, "Failed to initialize CGL context").ThrowAsJavaScriptException();
        return;
      }
      CGLSetCurrentContext(gl_context_);
      mpv_opengl_init_params gl_init = {
        get_proc_address,
        nullptr,
      };
      const char* api_type = MPV_RENDER_API_TYPE_OPENGL;
      mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(api_type)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        {MPV_RENDER_PARAM_INVALID, nullptr},
      };
      ret = mpv_render_context_create(&render_context_, handle_, params);
      if (ret < 0) {
        throw_mpv_error(env, "mpv_render_context_create(opengl)", ret);
        return;
      }
      set_mpv_render_update_callback(render_context_, on_mpv_render_update, this);
#elif defined(_WIN32)
      if (!init_gl()) {
        Napi::Error::New(env, "Failed to initialize WGL/D3D11 interop context").ThrowAsJavaScriptException();
        return;
      }
      wglMakeCurrent(win_dc_, win_gl_context_);
      mpv_opengl_init_params gl_init = {
        get_proc_address,
        nullptr,
      };
      const char* api_type = MPV_RENDER_API_TYPE_OPENGL;
      mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(api_type)},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        {MPV_RENDER_PARAM_INVALID, nullptr},
      };
      ret = mpv_render_context_create(&render_context_, handle_, params);
      if (ret < 0) {
        throw_mpv_error(env, "mpv_render_context_create(opengl)", ret);
        return;
      }
      set_mpv_render_update_callback(render_context_, on_mpv_render_update, this);
#else
      Napi::Error::New(env, "shared-texture mode is only implemented on macOS and Windows").ThrowAsJavaScriptException();
      return;
#endif
    } else {
      const char* api_type = MPV_RENDER_API_TYPE_SW;
      mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(api_type)},
        {MPV_RENDER_PARAM_INVALID, nullptr},
      };

      ret = mpv_render_context_create(&render_context_, handle_, params);
      if (ret < 0) {
        throw_mpv_error(env, "mpv_render_context_create", ret);
        return;
      }
      set_mpv_render_update_callback(render_context_, on_mpv_render_update, this);
    }
  }

  ~MpvPlayer() override {
    cleanup();
  }

 private:
#ifdef _WIN32
  inline static int d3d11_factory_token_ = 0;
  enum class D3d11Operation { Initialize, Render, Preview, Release, Close
#ifdef LAMPAUA_GPU_TEST
    , Marker, Fault
#endif
  };
  struct D3d11Request {
    D3d11Operation operation;
    int width = 0;
    int height = 0;
    uint64_t generation = 0;
    lampaua::GpuFrameKey key;
    std::string fault;
    std::optional<double> preview_start;
  };
  struct D3d11Result {
    std::optional<lampaua::D3d11Frame> frame;
    std::optional<lampaua::PreviewPixels> preview;
    bool released = false;
    std::optional<uint32_t> marker;
    std::string error;
  };
  class D3d11Worker : public Napi::AsyncWorker {
   public:
    D3d11Worker(MpvPlayer* owner, D3d11Operation operation, std::shared_ptr<D3d11Result> result,
                std::future<void> completion)
      : Napi::AsyncWorker(owner->Env(), "MPV D3D11 job"), owner_(owner), operation_(operation),
        result_(result), completion_(std::move(completion)),
        deferred_(Napi::Promise::Deferred::New(owner->Env())), state_(owner->d3d11_state_) { owner_->Ref(); }
    ~D3d11Worker() { owner_->Unref(); }
    Napi::Promise promise() { return deferred_.Promise(); }
    void Execute() override {
      completion_.wait();
      if (operation_ == D3d11Operation::Close) state_->thread.stop();
      if (!result_->error.empty()) {
        if (operation_ == D3d11Operation::Initialize) {
          auto cleanup = state_->close();
          if (cleanup.valid()) cleanup.wait();
          state_->thread.stop();
        }
        SetError(result_->error);
      }
    }
    void OnOK() override {
      if (operation_ == D3d11Operation::Initialize) {
        owner_->handle_ = state_->handle();
        owner_->render_context_ = state_->context();
        deferred_.Resolve(owner_->Value());
      } else if (operation_ == D3d11Operation::Render) {
        deferred_.Resolve(result_->frame && !owner_->cleanup_requested_ ? lampaua::gpu_frame(Env(), *result_->frame) : Env().Null());
      } else if (operation_ == D3d11Operation::Preview) {
        if (result_->preview && !owner_->cleanup_requested_) {
          const auto& pixels = *result_->preview;
          auto frame = Napi::Object::New(Env());
          frame.Set("width", pixels.width);
          frame.Set("height", pixels.height);
          frame.Set("rgba", Napi::Buffer<uint8_t>::Copy(Env(), pixels.rgba.data(), pixels.rgba.size()));
          deferred_.Resolve(frame);
        } else deferred_.Resolve(Env().Null());
      } else if (operation_ == D3d11Operation::Release) {
        deferred_.Resolve(Napi::Boolean::New(Env(), result_->released));
#ifdef LAMPAUA_GPU_TEST
      } else if (operation_ == D3d11Operation::Marker) {
        deferred_.Resolve(result_->marker ? Napi::Number::New(Env(), *result_->marker) : Env().Null());
      } else if (operation_ == D3d11Operation::Fault) {
        deferred_.Resolve(Env().Undefined());
#endif
      } else {
        owner_->cleanup_deferred_->Resolve(Env().Undefined());
        deferred_.Resolve(Env().Undefined());
      }
      finish();
    }
    void OnError(const Napi::Error& error) override {
      if (operation_ == D3d11Operation::Close) owner_->cleanup_deferred_->Reject(error.Value());
      deferred_.Reject(error.Value());
      finish();
    }
   private:
    void finish() {
      if (operation_ == D3d11Operation::Render || operation_ == D3d11Operation::Preview) {
        owner_->frame_active_ = false;
        if (owner_->cleanup_requested_) owner_->cleanup(true);
      }
    }
    MpvPlayer* owner_;
    D3d11Operation operation_;
    std::shared_ptr<D3d11Result> result_;
    std::future<void> completion_;
    Napi::Promise::Deferred deferred_;
    std::shared_ptr<lampaua::D3d11PlayerState> state_;
  };
  static Napi::Value D3d11Reject(Napi::Env env, const std::string& message) {
    auto promise = Napi::Promise::Deferred::New(env);
    promise.Reject(Napi::Error::New(env, message).Value());
    return promise.Promise();
  }
  static Napi::Value CreateD3d11Player(const Napi::CallbackInfo& info) {
    auto env = info.Env();
    uint64_t width, height;
    if (!info.Length() || !info[0].IsObject() ||
        !lampaua::gpu_integer(info[0].As<Napi::Object>().Get("width"), width, 3840) || !width ||
        !lampaua::gpu_integer(info[0].As<Napi::Object>().Get("height"), height, 2160) || !height)
      return D3d11Reject(env, "Invalid D3D11 dimensions");
    auto api = mpv_client_api_version();
    std::optional<double> preview_start;
    auto input = info[0].As<Napi::Object>();
    if (input.Has("previewStart")) {
      auto value = input.Get("previewStart");
      if (!value.IsNumber()) return D3d11Reject(env, "Invalid preview start");
      const auto seconds = value.As<Napi::Number>().DoubleValue();
      if (!(seconds >= 0 && seconds <= 9007199254740991.0) || width > 320 || height > 180)
        return D3d11Reject(env, "Invalid preview start or dimensions");
      preview_start = seconds;
    }
    if (api != MPV_CLIENT_API_VERSION) {
      auto promise = Napi::Promise::Deferred::New(env);
      auto error = Napi::Error::New(env, "MPV D3D11 runtime API must match the build headers");
      error.Set("code", "MPV_D3D11_API");
      error.Set("apiVersion", static_cast<double>(api));
      promise.Reject(error.Value());
      return promise.Promise();
    }
    auto options = Napi::Object::New(env);
    options.Set("mode", "d3d11");
    auto* reference = static_cast<Napi::FunctionReference*>(info.Data());
    auto instance = reference->New({options, Napi::External<int>::New(env, &d3d11_factory_token_)});
    auto* owner = Unwrap(instance);
    D3d11Request request{D3d11Operation::Initialize};
    request.width = static_cast<int>(width);
    request.height = static_cast<int>(height);
    request.preview_start = preview_start;
    owner->d3d11_preview_ = preview_start.has_value();
    return owner->QueueD3d11(request);
  }
  Napi::Value QueueD3d11(D3d11Request request) {
    if (!d3d11_state_) return D3d11Reject(Env(), "D3D11 player is unavailable");
    auto result = std::make_shared<D3d11Result>();
    auto job = [state = d3d11_state_, callbacks = d3d11_callbacks_, request, result] {
      switch (request.operation) {
        case D3d11Operation::Initialize:
          state->initialize(request.width, request.height, lampaua::D3d11Callbacks::wakeup,
            lampaua::D3d11Callbacks::render_update, callbacks.get(), callbacks, request.preview_start);
          break;
        case D3d11Operation::Render: result->frame = state->render(request.width, request.height, request.generation); break;
        case D3d11Operation::Preview: result->preview = state->preview(request.width, request.height); break;
        case D3d11Operation::Release: result->released = state->release(request.key); break;
        case D3d11Operation::Close: break;
#ifdef LAMPAUA_GPU_TEST
        case D3d11Operation::Marker: result->marker = state->marker(request.key); break;
        case D3d11Operation::Fault: state->fault(request.fault); break;
#endif
      }
      if (request.operation == D3d11Operation::Initialize || request.operation == D3d11Operation::Render || request.operation == D3d11Operation::Preview)
        result->error = state->error();
    };
    auto completion = request.operation == D3d11Operation::Close ? d3d11_state_->close() : d3d11_state_->thread.submit(std::move(job));
    if (!completion.valid()) {
      if (request.operation == D3d11Operation::Render || request.operation == D3d11Operation::Preview) frame_active_ = false;
      return D3d11Reject(Env(), "D3D11 queue is closed or full");
    }
    auto* worker = new D3d11Worker(this, request.operation, result, std::move(completion));
    auto promise = worker->promise();
    worker->Queue();
    return promise;
  }
  Napi::Value RenderD3d11Frame(const Napi::CallbackInfo& info) {
    uint64_t width, height, generation;
    if (info.Length() != 3 || !lampaua::gpu_integer(info[0], width, 3840) || !width ||
        !lampaua::gpu_integer(info[1], height, 2160) || !height ||
        !lampaua::gpu_integer(info[2], generation, 9007199254740991ULL) || !generation)
      return D3d11Reject(Env(), "Invalid D3D11 frame dimensions or generation");
    if (frame_active_ || cleanup_requested_ || retirement_requested_ || !d3d11_state_) return D3d11Reject(Env(), "D3D11 player busy or closing");
    D3d11Request request{D3d11Operation::Render};
    request.width = static_cast<int>(width);
    request.height = static_cast<int>(height);
    request.generation = generation;
    frame_active_ = true;
    return QueueD3d11(request);
  }
  Napi::Value ReleaseD3d11Frame(const Napi::CallbackInfo& info) {
    D3d11Request request{D3d11Operation::Release};
    if (!info.Length() || !lampaua::gpu_key(info[0], request.key)) return D3d11Reject(Env(), "Invalid D3D11 frame key");
    return QueueD3d11(request);
  }
  Napi::Value RenderPreviewFrame(const Napi::CallbackInfo& info) {
    if (!d3d11_preview_)
      return D3d11Reject(Env(), "CPU readback requires an isolated preview decoder");
    uint64_t width, height;
    if (info.Length() != 2 || !lampaua::gpu_integer(info[0], width, 320) || width < 2 ||
        !lampaua::gpu_integer(info[1], height, 180) || height < 2)
      return D3d11Reject(Env(), "Invalid preview dimensions");
    if (frame_active_ || cleanup_requested_ || retirement_requested_ || !d3d11_state_)
      return D3d11Reject(Env(), "Preview decoder busy or closing");
    D3d11Request request{D3d11Operation::Preview};
    request.width = static_cast<int>(width);
    request.height = static_cast<int>(height);
    frame_active_ = true;
    return QueueD3d11(request);
  }
  class RetirementWorker : public Napi::AsyncWorker {
   public:
    RetirementWorker(MpvPlayer* owner, uint64_t pending)
      : Napi::AsyncWorker(owner->Env(), "MPV playback retirement"), owner_(owner), handle_(owner->handle_), pending_(pending) {
      owner_->Ref();
    }
    ~RetirementWorker() { owner_->Unref(); }
    void Execute() override {
      // Never wait for the core on the D3D11 render thread or the JS thread.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      if (pending_ && !wait_reply(pending_, deadline, false)) return;
      const char* args[] = {"stop", nullptr};
      int result = mpv_command_async(handle_, 0, args);
      if (result < 0) { SetError("MPV retirement stop failed: " + mpv_error_text(result)); return; }
      if (!wait_reply(0, deadline, true)) return;
      while (std::chrono::steady_clock::now() < deadline) {
        int idle = 0;
        result = mpv_get_property_async(handle_, 0, "idle-active", MPV_FORMAT_FLAG);
        if (result < 0) { SetError("MPV idle query failed: " + mpv_error_text(result)); return; }
        if (!wait_reply(0, deadline, true, &idle)) return;
        if (idle) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      SetError("MPV playback retirement was not confirmed");
    }
    void OnOK() override {
      owner_->retirement_deferred_->Resolve(Env().Undefined());
      finish();
    }
    void OnError(const Napi::Error& error) override {
      owner_->retirement_deferred_->Reject(error.Value());
      finish();
    }
   private:
    bool wait_reply(uint64_t id, std::chrono::steady_clock::time_point deadline, bool require_success, int* idle = nullptr) {
      while (std::chrono::steady_clock::now() < deadline) {
        auto* event = mpv_wait_event(handle_, 0.005);
        const bool expected = idle ? event->event_id == MPV_EVENT_GET_PROPERTY_REPLY :
          (event->event_id == MPV_EVENT_COMMAND_REPLY || event->event_id == MPV_EVENT_SET_PROPERTY_REPLY);
        if (expected &&
            event->reply_userdata == id) {
          if (require_success && event->error < 0) {
            SetError("MPV retirement command failed: " + mpv_error_text(event->error));
            return false;
          }
          if (idle) {
            auto* property = static_cast<mpv_event_property*>(event->data);
            if (!property || property->format != MPV_FORMAT_FLAG || !property->data) {
              SetError("MPV idle query returned invalid data");
              return false;
            }
            *idle = *static_cast<int*>(property->data);
          }
          return true;
        }
      }
      SetError("MPV retirement command timed out");
      return false;
    }
    void finish() {
      owner_->retirement_active_ = false;
      if (owner_->cleanup_requested_) owner_->cleanup(true);
    }
    MpvPlayer* owner_;
    mpv_handle* handle_;
    uint64_t pending_;
  };
  Napi::Value RetireD3d11Playback(const Napi::CallbackInfo& info) {
    if (retirement_deferred_) return retirement_promise_.Value();
    if (!d3d11_state_ || !handle_ || cleanup_requested_)
      return D3d11Reject(Env(), "D3D11 player is unavailable or closing");
    retirement_deferred_ = std::make_unique<Napi::Promise::Deferred>(Napi::Promise::Deferred::New(Env()));
    retirement_promise_ = Napi::Persistent(retirement_deferred_->Promise());
    retirement_requested_ = true;
    retirement_active_ = true;
    const uint64_t pending = command_active_ && !commands_.empty() ? commands_.front().id : 0;
    if (pending) mpv_abort_async_command(handle_, pending);
    commands_.clear();
    command_active_ = false;
    d3d11_state_->thread.cancel_wait();
    (new RetirementWorker(this, pending))->Queue();
    return retirement_promise_.Value();
  }
#ifdef LAMPAUA_GPU_TEST
  Napi::Value InjectD3d11Fault(const Napi::CallbackInfo& info) {
    if (!info.Length() || !info[0].IsString()) return D3d11Reject(Env(), "Invalid D3D11 fault");
    D3d11Request request{D3d11Operation::Fault};
    request.fault = info[0].As<Napi::String>().Utf8Value();
    if (request.fault != "device-removed" && request.fault != "mutex-timeout" && request.fault != "timestamp-disjoint")
      return D3d11Reject(Env(), "Invalid D3D11 fault");
    return QueueD3d11(request);
  }
  Napi::Value ReadD3d11Marker(const Napi::CallbackInfo& info) {
    D3d11Request request{D3d11Operation::Marker};
    if (!info.Length() || !lampaua::gpu_key(info[0], request.key)) return D3d11Reject(Env(), "Invalid D3D11 frame key");
    return QueueD3d11(request);
  }
#endif
#endif
  class FrameWorker : public Napi::AsyncWorker {
   public:
    FrameWorker(MpvPlayer* owner, int width, int height)
        : Napi::AsyncWorker(owner->Env()), owner_(owner),
          deferred_(Napi::Promise::Deferred::New(owner->Env())),
          width_(width), height_(height),
          rgba_(static_cast<size_t>(width) * height * 4) {
      owner_->Ref();
    }

    Napi::Promise promise() const { return deferred_.Promise(); }

    void Execute() override {
      int size[2] = {width_, height_};
      int stride = width_ * 4;
      int block_for_target_time = 0;
      char format[] = "rgba";
      mpv_render_param params[] = {
        {MPV_RENDER_PARAM_SW_SIZE, size},
        {MPV_RENDER_PARAM_SW_FORMAT, format},
        {MPV_RENDER_PARAM_SW_STRIDE, &stride},
        {MPV_RENDER_PARAM_SW_POINTER, rgba_.data()},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block_for_target_time},
        {MPV_RENDER_PARAM_INVALID, nullptr},
      };
      mpv_render_context_update(owner_->render_context_);
      int ret = mpv_render_context_render(owner_->render_context_, params);
      if (ret < 0) SetError("mpv_render_context_render failed: " + mpv_error_text(ret));
    }

    void OnOK() override {
      auto frame = Napi::Object::New(Env());
      frame.Set("width", width_);
      frame.Set("height", height_);
      frame.Set("rgba", Napi::Buffer<uint8_t>::Copy(Env(), rgba_.data(), rgba_.size()));
      deferred_.Resolve(frame);
      finish();
    }

    void OnError(const Napi::Error& error) override {
      deferred_.Reject(error.Value());
      finish();
    }

   private:
    void finish() {
      owner_->frame_active_ = false;
      if (owner_->cleanup_requested_) owner_->cleanup(true);
      owner_->Unref();
    }
    MpvPlayer* owner_;
    Napi::Promise::Deferred deferred_;
    int width_;
    int height_;
    std::vector<uint8_t> rgba_;
  };

  class CleanupWorker : public Napi::AsyncWorker {
   public:
    CleanupWorker(MpvPlayer* owner, mpv_render_context* context, mpv_handle* handle)
        : Napi::AsyncWorker(owner->Env()), owner_(owner), context_(context), handle_(handle) {}

    void Execute() override {
      if (context_) mpv_render_context_free(context_);
      if (handle_) mpv_terminate_destroy(handle_);
    }

    void OnOK() override {
      owner_->cleanup_deferred_->Resolve(Env().Undefined());
      owner_->Unref();
    }

    void OnError(const Napi::Error& error) override {
      owner_->cleanup_deferred_->Reject(error.Value());
      owner_->Unref();
    }

   private:
    MpvPlayer* owner_;
    mpv_render_context* context_;
    mpv_handle* handle_;
  };

  struct PendingCommand {
    uint64_t id;
    std::string action;
    std::function<int(uint64_t)> submit;
  };

  void fail_commands(const std::string& action, int error) {
    command_errors_.push_back({action, error});
    // Do not load a source after its headers/options failed to apply.
    commands_.clear();
    command_active_ = false;
  }

  // Keep one request in flight: libmpv does not guarantee async request order.
  int enqueue(const char* action, std::function<int(uint64_t)> submit) {
    if (!handle_ || !alive_ || cleanup_requested_ || retirement_requested_) return MPV_ERROR_UNINITIALIZED;
    if (commands_.size() >= 128) return MPV_ERROR_EVENT_QUEUE_FULL;
    commands_.push_back({next_command_id_++, action, std::move(submit)});
    return command_active_ ? 0 : start_next_command(false);
  }

  int start_next_command(bool defer_errors) {
    while (!commands_.empty()) {
      int ret = commands_.front().submit(commands_.front().id);
      if (ret >= 0) {
        command_active_ = true;
        return 0;
      }
      if (defer_errors) fail_commands(commands_.front().action, ret);
      else commands_.clear();
      return ret;
    }
    return 0;
  }

  template <typename T>
  int property(const char* key, mpv_format format, T value) {
    return enqueue(key, [this, name = std::string(key), format, value](uint64_t id) mutable {
      return mpv_set_property_async(handle_, id, name.c_str(), format, &value);
    });
  }

  int property_string(const char* key, const std::string& value) {
    return enqueue(key, [this, name = std::string(key), value](uint64_t id) {
      const char* content = value.c_str();
      return mpv_set_property_async(handle_, id, name.c_str(), MPV_FORMAT_STRING, &content);
    });
  }

  void set_option(const char* key, const char* value) {
    if (handle_ && !Env().IsExceptionPending()) {
      int ret = mpv_set_option_string(handle_, key, value);
      if (ret < 0) throw_mpv_error(Env(), key, ret);
    }
  }

  void set_protocol_options(const char* option) {
    if (Env().IsExceptionPending()) return;
    char* key = const_cast<char*>("protocol_whitelist");
    mpv_node value{};
    value.format = MPV_FORMAT_STRING;
    value.u.string = const_cast<char*>("http,https,tcp,tls,crypto");
    mpv_node_list list{1, &value, &key};
    mpv_node node{};
    node.format = MPV_FORMAT_NODE_MAP;
    node.u.list = &list;
    int ret = mpv_set_option(handle_, option, MPV_FORMAT_NODE, &node);
    if (ret < 0) throw_mpv_error(Env(), option, ret);
  }

  void observe(const char* name, mpv_format format) {
    if (handle_) {
      mpv_observe_property(handle_, next_observer_id_++, name, format);
    }
  }

  int command(const std::vector<std::string>& args) {
    return enqueue(args.front().c_str(), [this, args](uint64_t id) {
      std::vector<const char*> c_args;
      for (const auto& arg : args) c_args.push_back(arg.c_str());
      c_args.push_back(nullptr);
      return mpv_command_async(handle_, id, c_args.data());
    });
  }

  static void call_js_no_args(Napi::Env env, Napi::Function callback) {
    if (!env || callback.IsEmpty()) return;
    callback.Call({});
  }

  static void on_mpv_render_update(void* ctx) {
    auto* self = static_cast<MpvPlayer*>(ctx);
    if (!self) return;
    std::lock_guard<std::mutex> lock(self->callback_mutex_);
    if (self->alive_ && self->update_callback_) {
      self->update_callback_.NonBlockingCall(call_js_no_args);
    }
  }

  static void on_mpv_wakeup(void* ctx) {
    auto* self = static_cast<MpvPlayer*>(ctx);
    if (!self) return;
    std::lock_guard<std::mutex> lock(self->callback_mutex_);
    if (self->alive_ && self->event_callback_) {
      self->event_callback_.NonBlockingCall(call_js_no_args);
    }
  }

  Napi::Value Open(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsString()) {
      Napi::TypeError::New(env, "open(path) requires a string path").ThrowAsJavaScriptException();
      return env.Undefined();
    }
    std::string path = info[0].As<Napi::String>().Utf8Value();
    http_error_ = 0;
    std::string format = "auto";
    if (info.Length() > 2) {
      if (!info[2].IsString()) {
        Napi::TypeError::New(env, "Invalid media format").ThrowAsJavaScriptException();
        return env.Undefined();
      }
      format = info[2].As<Napi::String>().Utf8Value();
      if (format != "auto" && format != "dash" && format != "hls") {
        Napi::TypeError::New(env, "Invalid media format").ThrowAsJavaScriptException();
        return env.Undefined();
      }
    }
    std::vector<std::string> headers;
    if (info.Length() > 1 && !info[1].IsUndefined()) {
      if (!info[1].IsArray() || info[1].As<Napi::Array>().Length() > 32) {
        Napi::TypeError::New(env, "Invalid HTTP headers").ThrowAsJavaScriptException();
        return env.Undefined();
      }
      Napi::Array values = info[1].As<Napi::Array>();
      size_t total = 0;
      for (uint32_t i = 0; i < values.Length(); i++) {
        Napi::Value value = values.Get(i);
        if (!value.IsString()) {
          Napi::TypeError::New(env, "Invalid HTTP header").ThrowAsJavaScriptException();
          return env.Undefined();
        }
        std::string header = value.As<Napi::String>().Utf8Value();
        total += header.size();
        if (header.find_first_of("\r\n") != std::string::npos ||
            header.find('\0') != std::string::npos || total > 32768) {
          Napi::TypeError::New(env, "Invalid HTTP header").ThrowAsJavaScriptException();
          return env.Undefined();
        }
        headers.push_back(std::move(header));
      }
    }
    int header_ret = enqueue("http-header-fields", [this, headers](uint64_t id) {
      std::vector<mpv_node> fields(headers.size());
      for (size_t i = 0; i < headers.size(); i++) {
        fields[i].format = MPV_FORMAT_STRING;
        fields[i].u.string = const_cast<char*>(headers[i].c_str());
      }
      mpv_node_list list{static_cast<int>(fields.size()), fields.data(), nullptr};
      mpv_node node{};
      node.format = MPV_FORMAT_NODE_ARRAY;
      node.u.list = &list;
      return mpv_set_property_async(handle_, id, "http-header-fields", MPV_FORMAT_NODE, &node);
    });
    if (header_ret < 0) {
      throw_mpv_error(env, "http-header-fields", header_ret);
      return env.Undefined();
    }
    // Only the two segmented HTTP formats may follow references. Forcing lavf
    // keeps their nested requests under the existing protocol whitelist.
    const bool manifest = format != "auto";
    for (const auto& option : std::vector<std::pair<const char*, const char*>>{
        {"demuxer", manifest ? "lavf" : ""},
        {"demuxer-lavf-format", manifest ? format.c_str() : ""},
        {"access-references", manifest ? "yes" : "no"},
        // The Ytdl proxy rejects open-ended track requests. Let curl advance
        // through bounded ranges instead of requesting the complete remainder.
        {"curl-max-request-size", format == "dash" ? "1048576" : "0"}}) {
      int ret = property_string(option.first, option.second);
      if (ret < 0) {
        throw_mpv_error(env, option.first, ret);
        return env.Undefined();
      }
    }
    int ret = command({"loadfile", path, "replace"});
    if (ret < 0) throw_mpv_error(env, "loadfile", ret);
    return env.Undefined();
  }

  Napi::Value Play(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    int flag = 0;
    int ret = property("pause", MPV_FORMAT_FLAG, flag);
    if (ret < 0) throw_mpv_error(env, "play", ret);
    return env.Undefined();
  }

  Napi::Value Pause(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    int flag = 1;
    int ret = property("pause", MPV_FORMAT_FLAG, flag);
    if (ret < 0) throw_mpv_error(env, "pause", ret);
    return env.Undefined();
  }

  Napi::Value Stop(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    int ret = command({"stop"});
    if (ret < 0) throw_mpv_error(env, "stop", ret);
    return env.Undefined();
  }

  Napi::Value Seek(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsNumber()) {
      Napi::TypeError::New(env, "seek(seconds) requires a number").ThrowAsJavaScriptException();
      return env.Undefined();
    }
    double seconds = info[0].As<Napi::Number>().DoubleValue();
    int ret = command({"seek", std::to_string(seconds), "absolute"});
    if (ret < 0) throw_mpv_error(env, "seek", ret);
    return env.Undefined();
  }

  Napi::Value SetVolume(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (info.Length() < 1 || !info[0].IsNumber()) {
      Napi::TypeError::New(env, "setVolume(value) requires a number").ThrowAsJavaScriptException();
      return env.Undefined();
    }
    double volume = std::clamp(info[0].As<Napi::Number>().DoubleValue(), 0.0, 100.0);
    int ret = property("volume", MPV_FORMAT_DOUBLE, volume);
    if (ret < 0) throw_mpv_error(env, "setVolume", ret);
    return env.Undefined();
  }

  Napi::Value SetSpeed(const Napi::CallbackInfo& info) {
    double value = info[0].As<Napi::Number>().DoubleValue();
    int ret = property("speed", MPV_FORMAT_DOUBLE, value);
    if (ret < 0) throw_mpv_error(info.Env(), "speed", ret);
    return info.Env().Undefined();
  }

  Napi::Value SetTrack(const Napi::CallbackInfo& info, const char* key) {
    std::string value = info[0].IsNumber()
        ? std::to_string(info[0].As<Napi::Number>().Int64Value())
        : info[0].As<Napi::String>().Utf8Value();
    int ret = property_string(key, value);
    if (ret < 0) throw_mpv_error(info.Env(), key, ret);
    return info.Env().Undefined();
  }
  Napi::Value SetAudioTrack(const Napi::CallbackInfo& info) { return SetTrack(info, "aid"); }
  Napi::Value SetSubtitleTrack(const Napi::CallbackInfo& info) { return SetTrack(info, "sid"); }

  Napi::Array TrackList(Napi::Env env, const mpv_node* node) {
    auto result = Napi::Array::New(env);
    if (node->format != MPV_FORMAT_NODE_ARRAY || !node->u.list) return result;
    for (int i = 0; i < std::min(node->u.list->num, 128); ++i) {
      auto& track = node->u.list->values[i];
      if (track.format != MPV_FORMAT_NODE_MAP || !track.u.list) continue;
      auto object = Napi::Object::New(env);
      for (int j = 0; j < track.u.list->num; ++j) {
        std::string key = track.u.list->keys[j];
        auto& value = track.u.list->values[j];
        if (key == "id" && value.format == MPV_FORMAT_INT64) object.Set(key, static_cast<double>(value.u.int64));
        if (key == "selected" && value.format == MPV_FORMAT_FLAG) object.Set(key, value.u.flag != 0);
        if ((key == "type" || key == "title" || key == "lang") && value.format == MPV_FORMAT_STRING)
          object.Set(key, std::string(value.u.string ? value.u.string : "").substr(0, 512));
      }
      result.Set(result.Length(), object);
    }
    return result;
  }

  Napi::Value SetUpdateCallback(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
#ifdef _WIN32
    if (d3d11_callbacks_) return SetD3d11Callback(info, true);
#endif
    std::lock_guard<std::mutex> lock(callback_mutex_);
    if (update_callback_) {
      update_callback_.Release();
      update_callback_ = nullptr;
    }
    if (info.Length() >= 1 && info[0].IsFunction()) {
      update_callback_ = Napi::ThreadSafeFunction::New(
        env,
        info[0].As<Napi::Function>(),
        "mpv-render-update",
        1,
        1
      );
    }
    return env.Undefined();
  }

  Napi::Value SetEventCallback(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
#ifdef _WIN32
    if (d3d11_callbacks_) return SetD3d11Callback(info, false);
#endif
    std::lock_guard<std::mutex> lock(callback_mutex_);
    if (event_callback_) {
      event_callback_.Release();
      event_callback_ = nullptr;
    }
    if (info.Length() >= 1 && info[0].IsFunction()) {
      event_callback_ = Napi::ThreadSafeFunction::New(
        env,
        info[0].As<Napi::Function>(),
        "mpv-event-wakeup",
        1,
        1
      );
    }
    return env.Undefined();
  }

  Napi::Value RenderFrame(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (mode_ == "d3d11") {
      Napi::Error::New(env, "CPU renderFrame is unavailable in D3D11 mode").ThrowAsJavaScriptException();
      return env.Undefined();
    }
    if (mode_ == "shared-texture") {
      Napi::Error::New(env, "renderFrame is unavailable in shared-texture mode").ThrowAsJavaScriptException();
      return env.Null();
    }
    if (!render_context_) {
      Napi::Error::New(env, "render context is not initialized").ThrowAsJavaScriptException();
      return env.Null();
    }

    int width = 960;
    int height = 540;
    if (info.Length() >= 2 && info[0].IsNumber() && info[1].IsNumber()) {
      width = std::max(2, info[0].As<Napi::Number>().Int32Value());
      height = std::max(2, info[1].As<Napi::Number>().Int32Value());
    }
    width = std::min(width, 1920);
    height = std::min(height, 1080);

    if (frame_active_ || cleanup_requested_) {
      Napi::Error::New(env, "A frame is already rendering or the player is closing").ThrowAsJavaScriptException();
      return env.Undefined();
    }
    // HDR conversion can be expensive; it must not own Electron's UI thread.
    frame_active_ = true;
    auto* work = new FrameWorker(this, width, height);
    auto promise = work->promise();
    work->Queue();
    return promise;
  }

  Napi::Value RenderSharedTexture(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    if (mode_ != "shared-texture") {
      Napi::Error::New(env, "renderSharedTexture is only available in shared-texture mode").ThrowAsJavaScriptException();
      return env.Null();
    }

#if !defined(__APPLE__) && !defined(_WIN32)
    Napi::Error::New(env, "renderSharedTexture is only implemented on macOS and Windows").ThrowAsJavaScriptException();
    return env.Null();
#elif defined(__APPLE__)
    int width = 960;
    int height = 540;
    if (info.Length() >= 2 && info[0].IsNumber() && info[1].IsNumber()) {
      width = std::max(2, info[0].As<Napi::Number>().Int32Value());
      height = std::max(2, info[1].As<Napi::Number>().Int32Value());
    }
    width = std::min(width, 3840);
    height = std::min(height, 2160);

    if (!ensure_iosurface_target(width, height)) {
      Napi::Error::New(env, "Failed to create IOSurface render target").ThrowAsJavaScriptException();
      return env.Null();
    }

    CGLSetCurrentContext(gl_context_);
    mpv_opengl_fbo fbo = {
      static_cast<int>(fbo_),
      width,
      height,
      GL_RGBA8,
    };
    int flip_y = 1;
    mpv_render_param params[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
      {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
      {MPV_RENDER_PARAM_INVALID, nullptr},
    };

    mpv_render_context_update(render_context_);
    int ret = mpv_render_context_render(render_context_, params);
    glFlush();
    if (ret < 0) {
      throw_mpv_error(env, "mpv_render_context_render(opengl)", ret);
      return env.Null();
    }

    Napi::Object handle = Napi::Object::New(env);
    uintptr_t surface_ptr = reinterpret_cast<uintptr_t>(surface_);
    handle.Set("ioSurface", Napi::Buffer<uint8_t>::Copy(
      env,
      reinterpret_cast<uint8_t*>(&surface_ptr),
      sizeof(surface_ptr)
    ));

    Napi::Object size = Napi::Object::New(env);
    size.Set("width", width);
    size.Set("height", height);

    Napi::Object rect = Napi::Object::New(env);
    rect.Set("x", 0);
    rect.Set("y", 0);
    rect.Set("width", width);
    rect.Set("height", height);

    Napi::Object colorSpace = Napi::Object::New(env);
    colorSpace.Set("primaries", "bt709");
    colorSpace.Set("transfer", "srgb");
    colorSpace.Set("matrix", "rgb");
    colorSpace.Set("range", "full");

    Napi::Object textureInfo = Napi::Object::New(env);
    textureInfo.Set("id", std::to_string(reinterpret_cast<uintptr_t>(surface_)));
    textureInfo.Set("pixelFormat", "bgra");
    textureInfo.Set("codedSize", size);
    textureInfo.Set("visibleRect", rect);
    textureInfo.Set("contentRect", rect);
    textureInfo.Set("timestamp", static_cast<double>(timestamp_us_++));
    textureInfo.Set("colorSpace", colorSpace);
    textureInfo.Set("handle", handle);

    return textureInfo;
#elif defined(_WIN32)
    int width = 960;
    int height = 540;
    if (info.Length() >= 2 && info[0].IsNumber() && info[1].IsNumber()) {
      width = std::max(2, info[0].As<Napi::Number>().Int32Value());
      height = std::max(2, info[1].As<Napi::Number>().Int32Value());
    }
    width = std::min(width, 3840);
    height = std::min(height, 2160);

    if (!ensure_dx_shared_target(width, height)) {
      Napi::Error::New(env, dx_error_.empty() ? "Failed to create WGL/D3D11 shared texture target" : dx_error_).ThrowAsJavaScriptException();
      return env.Null();
    }

    wglMakeCurrent(win_dc_, win_gl_context_);
    if (!wglDXLockObjectsNV_(dx_interop_device_, 1, &dx_interop_object_)) {
      Napi::Error::New(env, "wglDXLockObjectsNV failed").ThrowAsJavaScriptException();
      return env.Null();
    }

    glBindFramebuffer_(GL_FRAMEBUFFER, win_gl_fbo_);
    mpv_opengl_fbo fbo = {
      static_cast<int>(win_gl_fbo_),
      width,
      height,
      GL_RGBA8,
    };
    int flip_y = 1;
    mpv_render_param params[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
      {MPV_RENDER_PARAM_FLIP_Y, &flip_y},
      {MPV_RENDER_PARAM_INVALID, nullptr},
    };

    mpv_render_context_update(render_context_);
    int ret = mpv_render_context_render(render_context_, params);
    glFlush();
    BOOL unlocked = wglDXUnlockObjectsNV_(dx_interop_device_, 1, &dx_interop_object_);
    if (ret < 0) {
      throw_mpv_error(env, "mpv_render_context_render(opengl)", ret);
      return env.Null();
    }
    if (!unlocked) {
      Napi::Error::New(env, "wglDXUnlockObjectsNV failed").ThrowAsJavaScriptException();
      return env.Null();
    }

    HRESULT copy_hr = dx_keyed_mutex_->AcquireSync(0, 1000);
    if (FAILED(copy_hr)) {
      Napi::Error::New(env, "IDXGIKeyedMutex::AcquireSync failed: " + hex_u32(static_cast<unsigned long>(copy_hr))).ThrowAsJavaScriptException();
      return env.Null();
    }
    d3d_context_->CopyResource(d3d_export_texture_, d3d_interop_texture_);
    d3d_context_->Flush();
    copy_hr = dx_keyed_mutex_->ReleaseSync(0);
    if (FAILED(copy_hr)) {
      Napi::Error::New(env, "IDXGIKeyedMutex::ReleaseSync failed: " + hex_u32(static_cast<unsigned long>(copy_hr))).ThrowAsJavaScriptException();
      return env.Null();
    }

    Napi::Object handle = Napi::Object::New(env);
    uintptr_t nt_handle = reinterpret_cast<uintptr_t>(dx_shared_handle_);
    handle.Set("ntHandle", Napi::Buffer<uint8_t>::Copy(
      env,
      reinterpret_cast<uint8_t*>(&nt_handle),
      sizeof(nt_handle)
    ));

    Napi::Object size = Napi::Object::New(env);
    size.Set("width", width);
    size.Set("height", height);

    Napi::Object rect = Napi::Object::New(env);
    rect.Set("x", 0);
    rect.Set("y", 0);
    rect.Set("width", width);
    rect.Set("height", height);

    Napi::Object colorSpace = Napi::Object::New(env);
    colorSpace.Set("primaries", "bt709");
    colorSpace.Set("transfer", "srgb");
    colorSpace.Set("matrix", "rgb");
    colorSpace.Set("range", "full");

    Napi::Object textureInfo = Napi::Object::New(env);
    textureInfo.Set("id", std::to_string(reinterpret_cast<uintptr_t>(dx_shared_handle_)));
    textureInfo.Set("pixelFormat", "bgra");
    textureInfo.Set("codedSize", size);
    textureInfo.Set("visibleRect", rect);
    textureInfo.Set("contentRect", rect);
    textureInfo.Set("timestamp", static_cast<double>(timestamp_us_++));
    textureInfo.Set("colorSpace", colorSpace);
    textureInfo.Set("handle", handle);

    return textureInfo;
#endif
  }

  Napi::Value PollEvents(const Napi::CallbackInfo& info) {
    Napi::Env env = info.Env();
    Napi::Array events = Napi::Array::New(env);
    // The retirement worker exclusively drains the client queue until close.
    if (retirement_requested_) return events;
    uint32_t index = 0;
    std::vector<Napi::Object> failed_end_events;

    while (handle_) {
      mpv_event* event = mpv_wait_event(handle_, 0);
      if (!event || event->event_id == MPV_EVENT_NONE) break;
      if ((event->event_id == MPV_EVENT_COMMAND_REPLY || event->event_id == MPV_EVENT_SET_PROPERTY_REPLY) &&
          command_active_ && !commands_.empty() && event->reply_userdata == commands_.front().id) {
        if (event->error < 0) {
          fail_commands(commands_.front().action, event->error);
          continue;
        }
        commands_.pop_front();
        command_active_ = false;
        start_next_command(true);
        continue;
      }
      if (event->event_id == MPV_EVENT_FILE_LOADED) http_error_ = 0;
      if (event->event_id == MPV_EVENT_LOG_MESSAGE && event->data) {
        auto* log = static_cast<mpv_event_log_message*>(event->data);
        const std::string text = log->text ? log->text : "";
        const auto position = text.find("HTTP error ");
        if (position != std::string::npos) {
          const long status = std::strtol(text.c_str() + position + 11, nullptr, 10);
          if (status >= 400 && status < 600) http_error_ = static_cast<int>(status);
        }
        // Keep URLs, credentials and arbitrary provider messages native-only.
        continue;
      }

      Napi::Object item = Napi::Object::New(env);
      item.Set("id", static_cast<int>(event->event_id));
      item.Set("type", mpv_event_name(event->event_id));

      if (event->error < 0) {
        item.Set("error", mpv_error_text(event->error));
      }
      if (event->event_id == MPV_EVENT_END_FILE && event->data) {
        auto* end = static_cast<mpv_event_end_file*>(event->data);
        item.Set("reason", static_cast<int>(end->reason));
        if (end->error < 0) {
          item.Set("error", mpv_error_text(end->error));
          failed_end_events.push_back(item);
        }
      }

      if (event->event_id == MPV_EVENT_PROPERTY_CHANGE && event->data) {
        mpv_event_property* prop = static_cast<mpv_event_property*>(event->data);
        item.Set("name", prop->name ? prop->name : "");
        if (prop->data) {
          switch (prop->format) {
            case MPV_FORMAT_FLAG:
              item.Set("data", *static_cast<int*>(prop->data) != 0);
              break;
            case MPV_FORMAT_INT64:
              item.Set("data", static_cast<double>(*static_cast<int64_t*>(prop->data)));
              break;
            case MPV_FORMAT_DOUBLE:
              item.Set("data", *static_cast<double*>(prop->data));
              break;
            case MPV_FORMAT_NODE:
              item.Set("data", TrackList(env, static_cast<mpv_node*>(prop->data)));
              break;
            case MPV_FORMAT_STRING: {
              char* value = *static_cast<char**>(prop->data);
              item.Set("data", value ? value : "");
              break;
            }
            default:
              item.Set("data", env.Null());
              break;
          }
        } else {
          item.Set("data", env.Null());
        }
      }

      events.Set(index++, item);
    }

    // mpv can drain buffered curl logs after the corresponding end-file event.
    if (http_error_) {
      for (auto& item : failed_end_events) item.Set("error", "HTTP " + std::to_string(http_error_));
    }
    while (!command_errors_.empty()) {
      auto item = Napi::Object::New(env);
      item.Set("type", "command-error");
      item.Set("name", command_errors_.front().first);
      item.Set("error", mpv_error_text(command_errors_.front().second));
      events.Set(index++, item);
      command_errors_.pop_front();
    }

#ifdef _WIN32
    if (d3d11_callbacks_ && d3d11_callbacks_->failed && !d3d11_callbacks_->reported) {
      d3d11_callbacks_->reported = true;
      auto item = Napi::Object::New(env);
      item.Set("type", "command-error");
      item.Set("name", "callback");
      item.Set("error", "MPV notification callback failed");
      events.Set(index++, item);
    }
#endif
    return events;
  }

  Napi::Value Destroy(const Napi::CallbackInfo& info) {
    if (!cleanup_deferred_) {
      cleanup_deferred_ = std::make_unique<Napi::Promise::Deferred>(Napi::Promise::Deferred::New(info.Env()));
      cleanup_promise_ = Napi::Persistent(cleanup_deferred_->Promise());
      Ref();
      cleanup_requested_ = true;
#ifdef _WIN32
      if (d3d11_state_) d3d11_state_->thread.cancel_wait();
#endif
      cleanup(true);
    }
    return cleanup_promise_.Value();
  }

  void cleanup(bool asynchronous = false) {
    if (frame_active_ || retirement_active_) {
      cleanup_requested_ = true;
      return;
    }
    commands_.clear();
    command_errors_.clear();
    command_active_ = false;
    alive_ = false;
#ifdef _WIN32
    if (d3d11_state_) {
      d3d11_callbacks_->close();
      handle_ = nullptr;
      render_context_ = nullptr;
      if (asynchronous) {
        QueueD3d11(D3d11Request{D3d11Operation::Close});
        Unref(); // destroy's reference is replaced by the close worker's reference.
      } else {
        d3d11_state_.reset();
      }
      return;
    }
#endif
    if (handle_) {
      set_mpv_wakeup_callback(handle_, nullptr, nullptr);
    }
    if (render_context_) {
      set_mpv_render_update_callback(render_context_, nullptr, nullptr);
    }
    // Do not hold this lock while unregistering callbacks or destroying mpv.
    {
      std::lock_guard<std::mutex> lock(callback_mutex_);
      if (update_callback_) {
        update_callback_.Release();
        update_callback_ = nullptr;
      }
      if (event_callback_) {
        event_callback_.Release();
        event_callback_ = nullptr;
      }
    }
    mpv_render_context* worker_context = nullptr;
    mpv_handle* worker_handle = nullptr;
    if (asynchronous && mode_ != "shared-texture") {
      worker_context = render_context_;
      render_context_ = nullptr;
    } else if (render_context_) {
      // OpenGL context operations must stay on the owning thread.
      mpv_render_context_free(render_context_);
      render_context_ = nullptr;
    }
    if (asynchronous) {
      worker_handle = handle_;
      handle_ = nullptr;
    } else if (handle_) {
      mpv_terminate_destroy(handle_);
      handle_ = nullptr;
    }
#ifdef __APPLE__
    destroy_iosurface_target();
    if (gl_context_) {
      CGLDestroyContext(gl_context_);
      gl_context_ = nullptr;
    }
#endif
#ifdef _WIN32
    destroy_dx_shared_target();
    if (dx_interop_device_) {
      wglDXCloseDeviceNV_(dx_interop_device_);
      dx_interop_device_ = nullptr;
    }
    if (d3d_context_) {
      d3d_context_->Release();
      d3d_context_ = nullptr;
    }
    if (d3d_device_) {
      d3d_device_->Release();
      d3d_device_ = nullptr;
    }
    if (win_gl_context_) {
      wglMakeCurrent(nullptr, nullptr);
      wglDeleteContext(win_gl_context_);
      win_gl_context_ = nullptr;
    }
    if (win_dc_) {
      ReleaseDC(win_hwnd_, win_dc_);
      win_dc_ = nullptr;
    }
    if (win_hwnd_) {
      DestroyWindow(win_hwnd_);
      win_hwnd_ = nullptr;
    }
#endif
    if (asynchronous) (new CleanupWorker(this, worker_context, worker_handle))->Queue();
  }

#ifdef __APPLE__
  static void* get_proc_address(void*, const char* name) {
    return dlsym(RTLD_DEFAULT, name);
  }

  bool init_gl() {
    CGLPixelFormatAttribute attrs[] = {
      kCGLPFAAccelerated,
      kCGLPFAAllowOfflineRenderers,
      static_cast<CGLPixelFormatAttribute>(0),
    };
    CGLPixelFormatObj pixel_format = nullptr;
    GLint num_formats = 0;
    if (CGLChoosePixelFormat(attrs, &pixel_format, &num_formats) != kCGLNoError || !pixel_format) {
      return false;
    }
    CGLContextObj context = nullptr;
    CGLError error = CGLCreateContext(pixel_format, nullptr, &context);
    CGLDestroyPixelFormat(pixel_format);
    if (error != kCGLNoError || !context) {
      return false;
    }
    gl_context_ = context;
    return true;
  }

  void destroy_iosurface_target() {
    if (gl_context_) {
      CGLSetCurrentContext(gl_context_);
      if (fbo_) {
        glDeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
      }
      if (texture_) {
        glDeleteTextures(1, &texture_);
        texture_ = 0;
      }
    }
    if (surface_) {
      CFRelease(surface_);
      surface_ = nullptr;
    }
    surface_width_ = 0;
    surface_height_ = 0;
  }

  bool ensure_iosurface_target(int width, int height) {
    if (surface_ && surface_width_ == width && surface_height_ == height) {
      return true;
    }

    destroy_iosurface_target();
    CGLSetCurrentContext(gl_context_);

    CFMutableDictionaryRef props = CFDictionaryCreateMutable(
      kCFAllocatorDefault,
      0,
      &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks
    );
    if (!props) return false;

    auto set_number = [&](CFStringRef key, int value) {
      CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
      CFDictionarySetValue(props, key, number);
      CFRelease(number);
    };

    int pixel_format = 'BGRA';
    int bytes_per_row = static_cast<int>(IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, width * 4));
    int alloc_size = static_cast<int>(IOSurfaceAlignProperty(kIOSurfaceAllocSize, bytes_per_row * height));
    set_number(kIOSurfaceWidth, width);
    set_number(kIOSurfaceHeight, height);
    set_number(kIOSurfaceBytesPerElement, 4);
    set_number(kIOSurfaceBytesPerRow, bytes_per_row);
    set_number(kIOSurfaceAllocSize, alloc_size);
    set_number(kIOSurfacePixelFormat, pixel_format);

    IOSurfaceRef surface = IOSurfaceCreate(props);
    CFRelease(props);
    if (!surface) return false;

    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_RECTANGLE, texture_);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_RECTANGLE, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    CGLError error = CGLTexImageIOSurface2D(
      gl_context_,
      GL_TEXTURE_RECTANGLE,
      GL_RGBA,
      width,
      height,
      GL_BGRA,
      GL_UNSIGNED_INT_8_8_8_8_REV,
      surface,
      0
    );
    if (error != kCGLNoError) {
      CFRelease(surface);
      return false;
    }

    glGenFramebuffers(1, &fbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_RECTANGLE, texture_, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      CFRelease(surface);
      destroy_iosurface_target();
      return false;
    }

    surface_ = surface;
    surface_width_ = width;
    surface_height_ = height;
    return true;
  }
#endif

#ifdef _WIN32
  static void* get_proc_address(void*, const char* name) {
    void* proc = reinterpret_cast<void*>(wglGetProcAddress(name));
    if (proc) return proc;
    HMODULE opengl = GetModuleHandleA("opengl32.dll");
    if (!opengl) opengl = LoadLibraryA("opengl32.dll");
    return opengl ? reinterpret_cast<void*>(GetProcAddress(opengl, name)) : nullptr;
  }

  template <typename T>
  bool load_gl_proc(T& out, const char* name) {
    out = reinterpret_cast<T>(get_proc_address(nullptr, name));
    return out != nullptr;
  }

  bool init_gl() {
    HINSTANCE instance = GetModuleHandle(nullptr);
    WNDCLASSA wc = {};
    wc.lpfnWndProc = hidden_wnd_proc;
    wc.hInstance = instance;
    wc.lpszClassName = "ElectronMpvVideoHiddenGLWindow";
    RegisterClassA(&wc);

    win_hwnd_ = CreateWindowA(
      wc.lpszClassName,
      "electron-mpv-video-gl",
      WS_OVERLAPPEDWINDOW,
      0,
      0,
      1,
      1,
      nullptr,
      nullptr,
      instance,
      nullptr
    );
    if (!win_hwnd_) return false;

    win_dc_ = GetDC(win_hwnd_);
    if (!win_dc_) return false;

    PIXELFORMATDESCRIPTOR pfd = {};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;

    int pixel_format = ChoosePixelFormat(win_dc_, &pfd);
    if (!pixel_format || !SetPixelFormat(win_dc_, pixel_format, &pfd)) {
      return false;
    }

    win_gl_context_ = wglCreateContext(win_dc_);
    if (!win_gl_context_ || !wglMakeCurrent(win_dc_, win_gl_context_)) {
      return false;
    }

    if (!load_gl_proc(glGenFramebuffers_, "glGenFramebuffers") ||
        !load_gl_proc(glBindFramebuffer_, "glBindFramebuffer") ||
        !load_gl_proc(glFramebufferTexture2D_, "glFramebufferTexture2D") ||
        !load_gl_proc(glCheckFramebufferStatus_, "glCheckFramebufferStatus") ||
        !load_gl_proc(glDeleteFramebuffers_, "glDeleteFramebuffers") ||
        !load_gl_proc(wglDXOpenDeviceNV_, "wglDXOpenDeviceNV") ||
        !load_gl_proc(wglDXCloseDeviceNV_, "wglDXCloseDeviceNV") ||
        !load_gl_proc(wglDXRegisterObjectNV_, "wglDXRegisterObjectNV") ||
        !load_gl_proc(wglDXUnregisterObjectNV_, "wglDXUnregisterObjectNV") ||
        !load_gl_proc(wglDXLockObjectsNV_, "wglDXLockObjectsNV") ||
        !load_gl_proc(wglDXUnlockObjectsNV_, "wglDXUnlockObjectsNV")) {
      return false;
    }

    D3D_FEATURE_LEVEL levels[] = {
      D3D_FEATURE_LEVEL_11_1,
      D3D_FEATURE_LEVEL_11_0,
      D3D_FEATURE_LEVEL_10_1,
      D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL selected_level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(
      nullptr,
      D3D_DRIVER_TYPE_HARDWARE,
      nullptr,
      D3D11_CREATE_DEVICE_BGRA_SUPPORT,
      levels,
      ARRAYSIZE(levels),
      D3D11_SDK_VERSION,
      &d3d_device_,
      &selected_level,
      &d3d_context_
    );
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_WARP,
        nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels,
        ARRAYSIZE(levels),
        D3D11_SDK_VERSION,
        &d3d_device_,
        &selected_level,
        &d3d_context_
      );
      if (FAILED(hr)) return false;
    }

    dx_interop_device_ = wglDXOpenDeviceNV_(d3d_device_);
    return dx_interop_device_ != nullptr;
  }

  void destroy_dx_shared_target() {
    if (win_gl_context_) {
      wglMakeCurrent(win_dc_, win_gl_context_);
      if (dx_interop_object_) {
        wglDXUnregisterObjectNV_(dx_interop_device_, dx_interop_object_);
        dx_interop_object_ = nullptr;
      }
      if (win_gl_fbo_) {
        glDeleteFramebuffers_(1, &win_gl_fbo_);
        win_gl_fbo_ = 0;
      }
      if (win_gl_texture_) {
        glDeleteTextures(1, &win_gl_texture_);
        win_gl_texture_ = 0;
      }
    }
    if (dx_shared_handle_) {
      CloseHandle(dx_shared_handle_);
      dx_shared_handle_ = nullptr;
    }
    if (dx_keyed_mutex_) {
      dx_keyed_mutex_->Release();
      dx_keyed_mutex_ = nullptr;
    }
    if (d3d_export_texture_) {
      d3d_export_texture_->Release();
      d3d_export_texture_ = nullptr;
    }
    if (d3d_interop_texture_) {
      d3d_interop_texture_->Release();
      d3d_interop_texture_ = nullptr;
    }
    dx_width_ = 0;
    dx_height_ = 0;
  }

  bool ensure_dx_shared_target(int width, int height) {
    if (d3d_export_texture_ && d3d_interop_texture_ && dx_width_ == width && dx_height_ == height) {
      return true;
    }

    destroy_dx_shared_target();
    dx_error_.clear();
    wglMakeCurrent(win_dc_, win_gl_context_);

    D3D11_TEXTURE2D_DESC interop_desc = {};
    interop_desc.Width = static_cast<UINT>(width);
    interop_desc.Height = static_cast<UINT>(height);
    interop_desc.MipLevels = 1;
    interop_desc.ArraySize = 1;
    interop_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    interop_desc.SampleDesc.Count = 1;
    interop_desc.Usage = D3D11_USAGE_DEFAULT;
    interop_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    interop_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

    HRESULT hr = d3d_device_->CreateTexture2D(&interop_desc, nullptr, &d3d_interop_texture_);
    if (FAILED(hr)) {
      dx_error_ = "CreateTexture2D(interop) failed: " + hex_u32(static_cast<unsigned long>(hr));
      return false;
    }

    D3D11_TEXTURE2D_DESC export_desc = interop_desc;
    export_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    hr = d3d_device_->CreateTexture2D(&export_desc, nullptr, &d3d_export_texture_);
    if (FAILED(hr)) {
      dx_error_ = "CreateTexture2D(export) failed: " + hex_u32(static_cast<unsigned long>(hr));
      destroy_dx_shared_target();
      return false;
    }

    hr = d3d_export_texture_->QueryInterface(__uuidof(IDXGIKeyedMutex), reinterpret_cast<void**>(&dx_keyed_mutex_));
    if (FAILED(hr) || !dx_keyed_mutex_) {
      dx_error_ = "QueryInterface(IDXGIKeyedMutex) failed: " + hex_u32(static_cast<unsigned long>(hr));
      destroy_dx_shared_target();
      return false;
    }

    IDXGIResource1* dxgi_resource = nullptr;
    hr = d3d_export_texture_->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&dxgi_resource));
    if (FAILED(hr) || !dxgi_resource) {
      dx_error_ = "QueryInterface(IDXGIResource1) failed: " + hex_u32(static_cast<unsigned long>(hr));
      destroy_dx_shared_target();
      return false;
    }

    hr = dxgi_resource->CreateSharedHandle(
      nullptr,
      DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
      nullptr,
      &dx_shared_handle_
    );
    dxgi_resource->Release();
    if (FAILED(hr) || !dx_shared_handle_) {
      dx_error_ = "CreateSharedHandle failed: " + hex_u32(static_cast<unsigned long>(hr));
      destroy_dx_shared_target();
      return false;
    }

    glGenTextures(1, &win_gl_texture_);
    glBindTexture(GL_TEXTURE_2D, win_gl_texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    dx_interop_object_ = wglDXRegisterObjectNV_(
      dx_interop_device_,
      d3d_interop_texture_,
      win_gl_texture_,
      GL_TEXTURE_2D,
      WGL_ACCESS_WRITE_DISCARD_NV
    );
    if (!dx_interop_object_) {
      dx_error_ = "wglDXRegisterObjectNV failed: " + hex_u32(GetLastError());
      destroy_dx_shared_target();
      return false;
    }

    if (!wglDXLockObjectsNV_(dx_interop_device_, 1, &dx_interop_object_)) {
      dx_error_ = "wglDXLockObjectsNV(target setup) failed: " + hex_u32(GetLastError());
      destroy_dx_shared_target();
      return false;
    }

    glGenFramebuffers_(1, &win_gl_fbo_);
    glBindFramebuffer_(GL_FRAMEBUFFER, win_gl_fbo_);
    glFramebufferTexture2D_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, win_gl_texture_, 0);
    bool complete = glCheckFramebufferStatus_(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    wglDXUnlockObjectsNV_(dx_interop_device_, 1, &dx_interop_object_);
    if (!complete) {
      dx_error_ = "OpenGL framebuffer for WGL/D3D11 interop texture is incomplete";
      destroy_dx_shared_target();
      return false;
    }

    dx_width_ = width;
    dx_height_ = height;
    return true;
  }
#endif

  mpv_handle* handle_ = nullptr;
  int http_error_ = 0;
  mpv_render_context* render_context_ = nullptr;
  bool frame_active_ = false;
  bool d3d11_preview_ = false;
  bool cleanup_requested_ = false;
  bool retirement_requested_ = false;
  bool retirement_active_ = false;
  std::unique_ptr<Napi::Promise::Deferred> cleanup_deferred_;
  Napi::Reference<Napi::Promise> cleanup_promise_;
  std::deque<PendingCommand> commands_;
  std::deque<std::pair<std::string, int>> command_errors_;
  bool command_active_ = false;
  uint64_t next_command_id_ = 1;
  std::atomic<bool> alive_ = true;
  std::mutex callback_mutex_;
  Napi::ThreadSafeFunction update_callback_;
  Napi::ThreadSafeFunction event_callback_;
  uint64_t next_observer_id_ = 1;
  std::string mode_ = "software";
  int64_t timestamp_us_ = 0;
#ifdef __APPLE__
  CGLContextObj gl_context_ = nullptr;
  IOSurfaceRef surface_ = nullptr;
  GLuint texture_ = 0;
  GLuint fbo_ = 0;
  int surface_width_ = 0;
  int surface_height_ = 0;
#endif
#ifdef _WIN32
  Napi::Value SetD3d11Callback(const Napi::CallbackInfo& info, bool update) {
    std::lock_guard<std::mutex> lock(d3d11_callbacks_->mutex);
    auto& callback = update ? d3d11_callbacks_->update : d3d11_callbacks_->event;
    if (callback) { callback.Release(); callback = nullptr; }
    if (!d3d11_callbacks_->closed && info.Length() && info[0].IsFunction())
      callback = Napi::ThreadSafeFunction::New(info.Env(), info[0].As<Napi::Function>(), "mpv-d3d11-notify", 1, 1);
    return info.Env().Undefined();
  }
  std::shared_ptr<lampaua::D3d11PlayerState> d3d11_state_;
  std::unique_ptr<Napi::Promise::Deferred> retirement_deferred_;
  Napi::Reference<Napi::Promise> retirement_promise_;
  std::shared_ptr<lampaua::D3d11Callbacks> d3d11_callbacks_;
  HWND win_hwnd_ = nullptr;
  HDC win_dc_ = nullptr;
  HGLRC win_gl_context_ = nullptr;
  ID3D11Device* d3d_device_ = nullptr;
  ID3D11DeviceContext* d3d_context_ = nullptr;
  ID3D11Texture2D* d3d_interop_texture_ = nullptr;
  ID3D11Texture2D* d3d_export_texture_ = nullptr;
  IDXGIKeyedMutex* dx_keyed_mutex_ = nullptr;
  HANDLE dx_shared_handle_ = nullptr;
  HANDLE dx_interop_device_ = nullptr;
  HANDLE dx_interop_object_ = nullptr;
  GLuint win_gl_texture_ = 0;
  GLuint win_gl_fbo_ = 0;
  int dx_width_ = 0;
  int dx_height_ = 0;
  std::string dx_error_;
  PFNGLGENFRAMEBUFFERSPROC glGenFramebuffers_ = nullptr;
  PFNGLBINDFRAMEBUFFERPROC glBindFramebuffer_ = nullptr;
  PFNGLFRAMEBUFFERTEXTURE2DPROC glFramebufferTexture2D_ = nullptr;
  PFNGLCHECKFRAMEBUFFERSTATUSPROC glCheckFramebufferStatus_ = nullptr;
  PFNGLDELETEFRAMEBUFFERSPROC glDeleteFramebuffers_ = nullptr;
  PFNWGLDXOPENDEVICENVPROC wglDXOpenDeviceNV_ = nullptr;
  PFNWGLDXCLOSEDEVICENVPROC wglDXCloseDeviceNV_ = nullptr;
  PFNWGLDXREGISTEROBJECTNVPROC wglDXRegisterObjectNV_ = nullptr;
  PFNWGLDXUNREGISTEROBJECTNVPROC wglDXUnregisterObjectNV_ = nullptr;
  PFNWGLDXLOCKOBJECTSNVPROC wglDXLockObjectsNV_ = nullptr;
  PFNWGLDXUNLOCKOBJECTSNVPROC wglDXUnlockObjectsNV_ = nullptr;
#endif
};

Napi::Object Init(Napi::Env env, Napi::Object exports) {
#if defined(_WIN32) && defined(LAMPAUA_GPU_TEST)
  lampaua::RegisterD3d11TestProducer(env, exports);
#endif
  return MpvPlayer::Init(env, exports);
}

NODE_API_MODULE(mpv_addon, Init)

}  // namespace
