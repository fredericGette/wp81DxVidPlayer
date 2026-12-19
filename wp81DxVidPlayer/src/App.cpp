#include "App.h"
#include "Common/DirectXHelper.h"

using namespace wp81DxVidPlayer;

using namespace Microsoft::WRL;
using namespace Microsoft::WRL::Wrappers;
using namespace ABI::Windows::ApplicationModel;
using namespace ABI::Windows::ApplicationModel::Core;
using namespace ABI::Windows::ApplicationModel::Activation;
using namespace ABI::Windows::UI::Core;
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Graphics::Display;
using namespace ABI::Windows::Phone::UI::Input;

// Hidden by the phone partition of the SDK headers (exported by kernelbase / mincore.lib).
extern "C" __declspec(dllimport) PVOID WINAPI AddVectoredExceptionHandler(ULONG First, LONG (CALLBACK* Handler)(EXCEPTION_POINTERS*));
extern "C" __declspec(dllimport) DWORD WINAPI GetModuleFileNameW(HMODULE hModule, LPWSTR lpFilename, DWORD nSize);
extern "C" __declspec(dllimport) BOOL WINAPI GetModuleHandleExW(DWORD dwFlags, LPCWSTR lpModuleName, HMODULE* phModule);
#ifndef GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 0x00000002
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 0x00000004
#endif

// Logs the exceptions (first chance), to find where a crash happens: code, address, module + offset.
static LONG CALLBACK LogException(EXCEPTION_POINTERS* info)
{
	DWORD code = info->ExceptionRecord->ExceptionCode;
	if (code == 0x406D1388 /* thread name */ || code == 0x40010006 /* OutputDebugString */ || code == 0x4001000A ||
		code == 0xE06D7363 /* C++ exception, thrown and caught inside Media Foundation */)
	{
		return EXCEPTION_CONTINUE_SEARCH;
	}
	void* address = info->ExceptionRecord->ExceptionAddress;
	HMODULE module = nullptr;
	wchar_t name[MAX_PATH] = L"?";
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)address, &module))
	{
		GetModuleFileNameW(module, name, MAX_PATH);
	}
	DX::Log("Exception 0x%08X at %p (%S+0x%X) thread %u, info %p %p", (unsigned)code, address, name,
		(unsigned)((char*)address - (char*)module), (unsigned)GetCurrentThreadId(),
		info->ExceptionRecord->NumberParameters > 0 ? (void*)info->ExceptionRecord->ExceptionInformation[0] : nullptr,
		info->ExceptionRecord->NumberParameters > 1 ? (void*)info->ExceptionRecord->ExceptionInformation[1] : nullptr);
	return EXCEPTION_CONTINUE_SEARCH;
}

// The main function is only used to initialize our IFrameworkView class.
// C++/CX equivalent: [Platform::MTAThread] int main(Platform::Array<Platform::String^>^)
int main()
{
	RoInitializeWrapper roInit(RO_INIT_MULTITHREADED);
	DX::ThrowIfFailed(roInit);

	DX::Log("wp81DxVidPlayer started");
	AddVectoredExceptionHandler(1, LogException);

	ComPtr<ICoreApplication> coreApplication;
	DX::ThrowIfFailed(GetActivationFactory(HStringReference(RuntimeClass_Windows_ApplicationModel_Core_CoreApplication).Get(), &coreApplication));

	ComPtr<Direct3DApplicationSource> direct3DApplicationSource = Make<Direct3DApplicationSource>();
	DX::ThrowIfFailed(coreApplication->Run(direct3DApplicationSource.Get()));
	return 0;
}

IFACEMETHODIMP Direct3DApplicationSource::CreateView(IFrameworkView** view)
{
	return Make<App>().CopyTo(view);
}

App::App() :
	m_windowClosed(false),
	m_windowVisible(true)
{
}

// The first method called when the IFrameworkView is being created.
IFACEMETHODIMP App::Initialize(ICoreApplicationView* applicationView)
{
	// Register event handlers for app lifecycle. This example includes Activated, so that we
	// can make the CoreWindow active and start rendering on the window.
	EventRegistrationToken token;

	DX::ThrowIfFailed(applicationView->add_Activated(
		Callback<__FITypedEventHandler_2_Windows__CApplicationModel__CCore__CCoreApplicationView_Windows__CApplicationModel__CActivation__CIActivatedEventArgs>(
			this, &App::OnActivated).Get(),
		&token));

	ComPtr<ICoreApplication> coreApplication;
	DX::ThrowIfFailed(GetActivationFactory(HStringReference(RuntimeClass_Windows_ApplicationModel_Core_CoreApplication).Get(), &coreApplication));

	DX::ThrowIfFailed(coreApplication->add_Suspending(
		Callback<__FIEventHandler_1_Windows__CApplicationModel__CSuspendingEventArgs>(this, &App::OnSuspending).Get(),
		&token));

	DX::ThrowIfFailed(coreApplication->add_Resuming(
		Callback<__FIEventHandler_1_IInspectable>(this, &App::OnResuming).Get(),
		&token));

	// At this point we have access to the device.
	// We can create the device-dependent resources.
	m_deviceResources = std::make_shared<DX::DeviceResources>();
	return S_OK;
}

// Called when the CoreWindow object is created (or re-created).
IFACEMETHODIMP App::SetWindow(ICoreWindow* window)
{
	m_window = window;

	EventRegistrationToken token;

	DX::ThrowIfFailed(window->add_VisibilityChanged(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CVisibilityChangedEventArgs>(
			this, &App::OnVisibilityChanged).Get(),
		&token));

	DX::ThrowIfFailed(window->add_Closed(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CCoreWindowEventArgs>(
			this, &App::OnWindowClosed).Get(),
		&token));

	ComPtr<IDisplayInformationStatics> displayInformationStatics;
	DX::ThrowIfFailed(GetActivationFactory(HStringReference(RuntimeClass_Windows_Graphics_Display_DisplayInformation).Get(), &displayInformationStatics));

	DX::ThrowIfFailed(displayInformationStatics->add_DisplayContentsInvalidated(
		Callback<__FITypedEventHandler_2_Windows__CGraphics__CDisplay__CDisplayInformation_IInspectable>(
			this, &App::OnDisplayContentsInvalidated).Get(),
		&token));

	// Before SizeChanged/OrientationChanged and the rotation preference: changing the preference raises
	// SizeChanged synchronously, and DeviceResources needs the window to handle it.
	m_deviceResources->SetWindow(window);

	DX::ThrowIfFailed(window->add_SizeChanged(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CWindowSizeChangedEventArgs>(
			this, &App::OnWindowSizeChanged).Get(),
		&token));

	DX::ThrowIfFailed(window->add_PointerPressed(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CPointerEventArgs>(
			this, &App::OnPointerPressed).Get(),
		&token));

	DX::ThrowIfFailed(window->add_PointerMoved(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CPointerEventArgs>(
			this, &App::OnPointerMoved).Get(),
		&token));

	DX::ThrowIfFailed(window->add_PointerReleased(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CPointerEventArgs>(
			this, &App::OnPointerReleased).Get(),
		&token));

	DX::ThrowIfFailed(window->add_PointerCaptureLost(
		Callback<__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CPointerEventArgs>(
			this, &App::OnPointerCaptureLost).Get(),
		&token));

	ComPtr<IHardwareButtonsStatics> hardwareButtons;
	DX::ThrowIfFailed(GetActivationFactory(HStringReference(RuntimeClass_Windows_Phone_UI_Input_HardwareButtons).Get(), &hardwareButtons));
	DX::ThrowIfFailed(hardwareButtons->add_BackPressed(
		Callback<__FIEventHandler_1_Windows__CPhone__CUI__CInput__CBackPressedEventArgs>(this, &App::OnBackPressed).Get(),
		&token));

	// The screen stays in portrait: VideoRenderer rotates the landscape video 90 degrees to the right itself.
	DX::ThrowIfFailed(displayInformationStatics->put_AutoRotationPreferences(DisplayOrientations_Portrait));

	ComPtr<IDisplayInformation> displayInformation;
	DX::ThrowIfFailed(displayInformationStatics->GetForCurrentView(&displayInformation));
	DX::ThrowIfFailed(displayInformation->add_OrientationChanged(
		Callback<__FITypedEventHandler_2_Windows__CGraphics__CDisplay__CDisplayInformation_IInspectable>(
			this, &App::OnOrientationChanged).Get(),
		&token));

	// Keep the screen on.
	ComPtr<IInspectable> displayRequest;
	if (SUCCEEDED(RoActivateInstance(HStringReference(RuntimeClass_Windows_System_Display_DisplayRequest).Get(), &displayRequest)) &&
		SUCCEEDED(displayRequest.As(&m_displayRequest)))
	{
		HRESULT hr = m_displayRequest->RequestActive();
		DX::Log("DisplayRequest.RequestActive hr=0x%08X", (unsigned)hr);
	}

	return S_OK;
}

// Initializes scene resources, or loads a previously saved app state.
IFACEMETHODIMP App::Load(HSTRING /*entryPoint*/)
{
	if (m_main == nullptr)
	{
		m_main = std::unique_ptr<wp81DxVidPlayerMain>(new wp81DxVidPlayerMain(m_deviceResources));
	}
	return S_OK;
}

// This method is called after the window becomes active.
IFACEMETHODIMP App::Run()
{
	ComPtr<ICoreDispatcher> dispatcher;
	DX::ThrowIfFailed(m_window->get_Dispatcher(&dispatcher));

	while (!m_windowClosed)
	{
		if (m_windowVisible)
		{
			DX::ThrowIfFailed(dispatcher->ProcessEvents(CoreProcessEventsOption_ProcessAllIfPresent));

			m_main->Update();

			if (m_main->Render())
			{
				m_deviceResources->Present();
			}
		}
		else
		{
			DX::ThrowIfFailed(dispatcher->ProcessEvents(CoreProcessEventsOption_ProcessOneAndAllPending));
		}
	}
	return S_OK;
}

// Required for IFrameworkView.
// Terminate events do not cause Uninitialize to be called. It will be called if your IFrameworkView
// class is torn down while the app is in the foreground.
IFACEMETHODIMP App::Uninitialize()
{
	return S_OK;
}

// Application lifecycle event handlers.

HRESULT App::OnActivated(ICoreApplicationView* applicationView, IActivatedEventArgs* /*args*/)
{
	// Run() won't start until the CoreWindow is activated.
	ComPtr<ICoreWindow> window;
	DX::ThrowIfFailed(applicationView->get_CoreWindow(&window));
	return window->Activate();
}

HRESULT App::OnSuspending(IInspectable* /*sender*/, ISuspendingEventArgs* /*args*/)
{
	DX::Log("Suspending");

	// The template requests a deferral and trims asynchronously. Trim() is quick,
	// so it is simply done synchronously here; no deferral is needed.
	if (m_main) m_main->Suspend();
	m_deviceResources->Trim();
	return S_OK;
}

HRESULT App::OnResuming(IInspectable* /*sender*/, IInspectable* /*args*/)
{
	DX::Log("Resuming");

	// Restore any data or state that was unloaded on suspend. By default, data
	// and state are persisted when resuming from suspend. Note that this event
	// does not occur if the app was previously terminated.

	if (m_main) m_main->Resume();
	return S_OK;
}

// Window event handlers.

HRESULT App::OnVisibilityChanged(ICoreWindow* /*sender*/, IVisibilityChangedEventArgs* args)
{
	boolean visible;
	DX::ThrowIfFailed(args->get_Visible(&visible));
	m_windowVisible = visible != 0;
	return S_OK;
}

HRESULT App::OnWindowClosed(ICoreWindow* /*sender*/, ICoreWindowEventArgs* /*args*/)
{
	m_windowClosed = true;
	return S_OK;
}

HRESULT App::OnWindowSizeChanged(ICoreWindow* /*sender*/, IWindowSizeChangedEventArgs* args)
{
	ABI::Windows::Foundation::Size size;
	DX::ThrowIfFailed(args->get_Size(&size));
	m_deviceResources->SetLogicalSize(size);
	if (m_main) m_main->CreateWindowSizeDependentResources();
	return S_OK;
}

// The screen is always in portrait: the position (DIPs) is the one of the drawing.
static float PointerY(IPointerEventArgs* args)
{
	ComPtr<ABI::Windows::UI::Input::IPointerPoint> point;
	ABI::Windows::Foundation::Point position = {};
	DX::ThrowIfFailed(args->get_CurrentPoint(&point));
	DX::ThrowIfFailed(point->get_Position(&position));
	return position.Y;
}

HRESULT App::OnPointerPressed(ICoreWindow* /*sender*/, IPointerEventArgs* args)
{
	if (m_main) m_main->PointerPressed(PointerY(args));
	return S_OK;
}

HRESULT App::OnPointerMoved(ICoreWindow* /*sender*/, IPointerEventArgs* args)
{
	if (m_main) m_main->PointerMoved(PointerY(args));
	return S_OK;
}

HRESULT App::OnPointerReleased(ICoreWindow* /*sender*/, IPointerEventArgs* args)
{
	if (m_main) m_main->PointerReleased(PointerY(args));
	return S_OK;
}

HRESULT App::OnPointerCaptureLost(ICoreWindow* /*sender*/, IPointerEventArgs* /*args*/)
{
	if (m_main) m_main->PointerLost();
	return S_OK;
}

HRESULT App::OnBackPressed(IInspectable* /*sender*/, IBackPressedEventArgs* args)
{
	// Not handled in the menu: the system leaves the application.
	if (m_main && m_main->GoBack()) return args->put_Handled(TRUE);
	return S_OK;
}

// DisplayInformation event handlers.

HRESULT App::OnOrientationChanged(IDisplayInformation* sender, IInspectable* /*args*/)
{
	DisplayOrientations orientation;
	DX::ThrowIfFailed(sender->get_CurrentOrientation(&orientation));
	m_deviceResources->SetCurrentOrientation(orientation);
	if (m_main) m_main->CreateWindowSizeDependentResources();
	return S_OK;
}

HRESULT App::OnDisplayContentsInvalidated(IDisplayInformation* /*sender*/, IInspectable* /*args*/)
{
	m_deviceResources->ValidateDevice();
	return S_OK;
}
