import std;
import synodic.soul.raster;
import synodic.honesty.test;

using namespace honesty::test;
using namespace honesty::test::literals;

namespace
{
	template<typename Function>
	bool ThrowsLogicError(Function&& function)
	{
		try {
			function();
		} catch (const std::logic_error&) {
			return true;
		}
		return false;
	}

	Suite SUITE("render_target", [](const Fixture&) -> Generator {
		co_yield "mock_render_and_present"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			std::map<std::uint64_t, std::vector<std::uint32_t>> images;
			RenderTargetDescription description{1, 1, Format::RGBA8_UNORM, TargetColorSpace::Srgb, 1, 1};
			const auto oldGeneration = targets.Configure(description, 1);
			images.emplace(oldGeneration, std::vector<std::uint32_t>(1));
			const auto first = targets.Acquire().value();
			images.at(first.generation)[first.image] = 0xff123456;
			targets.Publish(first);
			targets.Present(first);
			requirements.Expect(images.at(first.generation)[first.image] == 0xff123456);

			const auto newGeneration = targets.Configure(description, 1);
			images.emplace(newGeneration, std::vector<std::uint32_t>(1));
			requirements.Expect(targets.CollectRetired().empty());
			requirements.Expect(images.at(first.generation)[first.image] == 0xff123456);
			targets.Release(first);
			for (const auto retired : targets.CollectRetired()) {
				images.erase(retired);
			}
			requirements.Expect(!images.contains(oldGeneration));
			requirements.Expect(images.contains(newGeneration));
		};

		co_yield "release_and_retirement"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			RenderTargetDescription description{128, 64, Format::RGBA8_UNORM, TargetColorSpace::Srgb, 1, 1};
			const auto firstGeneration = targets.Configure(description, 1);
			auto frame = targets.Acquire().value();
			requirements.Expect(frame.generation == firstGeneration);
			requirements.Expect(targets.Description(frame).width == 128);
			requirements.Expect(!targets.Acquire().has_value());
			targets.Publish(frame);
			targets.Present(frame);

			description.width = 256;
			const auto secondGeneration = targets.Configure(description, 1);
			requirements.Expect(secondGeneration != firstGeneration);
			requirements.Expect(targets.CollectRetired().empty());
			auto nextFrame = targets.Acquire().value();
			requirements.Expect(nextFrame.generation == secondGeneration);
			requirements.Expect(targets.Description(frame).width == 128);
			requirements.Expect(targets.Description(nextFrame).width == 256);
			targets.Release(frame);
			const auto retired = targets.CollectRetired();
			requirements.Expect(retired.size() == 1 && retired[0] == firstGeneration);
			targets.Cancel(nextFrame);
			targets.Suspend();
			requirements.Expect(!targets.Acquire().has_value());
			const auto last = targets.CollectRetired();
			requirements.Expect(last.size() == 1 && last[0] == secondGeneration);
		};

		co_yield "rejects_stale_and_invalid_transitions"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			targets.Configure({32, 32, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1, 1}, 1);
			const auto first = targets.Acquire().value();
			RenderTargetLeases other;
			other.Configure({32, 32, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1, 1}, 1);
			const auto otherLease = other.Acquire().value();
			requirements.Expect(ThrowsLogicError([&] { targets.Publish(otherLease); }));
			other.Cancel(otherLease);
			requirements.Expect(ThrowsLogicError([&] { targets.Release(first); }));
			targets.Cancel(first);
			const auto second = targets.Acquire().value();
			requirements.Expect(ThrowsLogicError([&] { targets.Publish(first); }));
			targets.Publish(second);
			targets.Discard(second);
			requirements.Expect(ThrowsLogicError([&] { targets.Discard(second); }));
		};

		co_yield "attached_images_block_retirement"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			const auto generation = targets.Configure(
				{32, 32, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1, 1}, 1);
			const auto lease = targets.Acquire().value();
			std::optional<RenderTargetLeases::Attachment> attachment(targets.AttachImage(lease));
			requirements.Expect(ThrowsLogicError([&] { (void)targets.AttachImage(lease); }));
			requirements.Expect(ThrowsLogicError([&] { targets.BeginDetachImage(generation, lease.image); }));
			targets.Suspend();
			targets.Cancel(lease);
			requirements.Expect(targets.CollectRetired().empty());
			targets.BeginDetachImage(generation, lease.image);
			requirements.Expect(targets.CollectRetired().empty());
			attachment.reset();
			const auto retired = targets.CollectRetired();
			requirements.Expect(retired.size() == 1 && retired.front() == generation);
		};

		co_yield "concurrent_acquisition"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			targets.Configure({32, 32, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1, 1}, 2);
			std::latch start(1);
			std::latch acquired(8);
			std::atomic<int> successes = 0;
			std::vector<std::jthread> threads;
			for (int i = 0; i < 8; ++i) {
				threads.emplace_back([&] {
					start.wait();
					auto lease = targets.Acquire();
					if (lease) {
						++successes;
					}
					acquired.count_down();
					acquired.wait();
					if (lease) {
						targets.Cancel(*lease);
					}
				});
			}
			start.count_down();
			threads.clear();
			requirements.Expect(successes == 2);
		};

		co_yield "validates_description"_test = [](const Requirements& requirements) {
			RenderTargetLeases targets;
			RenderTargetDescription description{32, 32, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1, 1};
			description.width = 0;
			requirements.Expect(ThrowsLogicError([&] { targets.Configure(description, 1); }));
			description.width = 32;
			description.samples = 3;
			requirements.Expect(ThrowsLogicError([&] { targets.Configure(description, 1); }));
			description.samples = 1;
			description.format = Format::D32_FLOAT;
			requirements.Expect(ThrowsLogicError([&] { targets.Configure(description, 1); }));
			description.format = Format::RGBA8_UNORM;
			description.device = 0;
			requirements.Expect(ThrowsLogicError([&] { targets.Configure(description, 1); }));
			description.device = 1;
			description.colorSpace = static_cast<TargetColorSpace>(99);
			requirements.Expect(ThrowsLogicError([&] { targets.Configure(description, 1); }));
		};
	});

	SuiteRegistrar _(SUITE);
}
