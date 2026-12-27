#include <SDL3/SDL.h>

import std;
import synodic.soul.backend.sdl;
import synodic.soul.input.backend.sdl;
import synodic.soul.window.backend.sdl;
import synodic.honesty.test;

using namespace honesty::test;
using namespace honesty::test::literals;

namespace
{
	class TestWindowBackend : public SDLWindowBackend
	{
	public:
		using SDLWindowBackend::SDLWindowBackend;

		void Activate() { active_ = true; }
		void AddWindow(const WindowParameters& parameters) { windows_.emplace_back(parameters); }
	};

	Suite SUITE("sdl_window", [](const Fixture&) -> Generator {
		co_yield "rebinds_input_after_move"_test = [](const Requirements& requirements) {
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
			SDLBackend backend;
			requirements.Expect(SDL_WasInit(SDL_INIT_EVENTS) != 0);
			TestWindowBackend original(backend);
			original.Activate();
			SDLInputBackend input(backend, original);
			TestWindowBackend moved(std::move(original));
			input.SetWindowBackend(moved);
			SDL_Event event{};
			event.type = SDL_EVENT_QUIT;
			requirements.Expect(SDL_PushEvent(&event));
			input.Poll();
			requirements.Expect(!moved.Active());
		};

		co_yield "notifies_before_removal"_test = [](const Requirements& requirements) {
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
			SDLBackend backend;
			TestWindowBackend windows(backend);
			WindowParameters parameters{};
			windows.AddWindow(parameters);
			bool called = false;
			windows.SetBeforeWindowRemoved([&](SDLWindow& removed) {
				called = &removed == windows.GetWindow(0) && windows.GetWindowCount() == 1;
			});
			windows.DestroyWindow(0);
			requirements.Expect(called);
			requirements.Expect(windows.GetWindowCount() == 0);
		};
	});

	SuiteRegistrar _(SUITE);
}
