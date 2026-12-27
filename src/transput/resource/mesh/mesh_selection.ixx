export module synodic.soul.transput:mesh_selection;

import std;
import :mesh_loader;

export namespace synodic::soul::mesh
{
	class MeshSelection
	{
	public:
		using Request = std::uint64_t;

		[[nodiscard]] Request Begin()
		{
			std::lock_guard lock(mutex_);
			auto previous = next_.load(std::memory_order_relaxed);
			do
			{
				if (previous == std::numeric_limits<Request>::max())
					throw std::overflow_error("Mesh selection request identifiers exhausted");
			} while (!next_.compare_exchange_weak(previous, previous + 1, std::memory_order_relaxed));
			pending_ = previous + 1;
			return pending_;
		}

		[[nodiscard]] bool Complete(Request request, LoadedMesh mesh)
		{
			std::lock_guard lock(mutex_);
			if (request == 0 || request != pending_)
				return false;
			current_ = std::make_shared<const LoadedMesh>(std::move(mesh));
			pending_ = 0;
			return true;
		}

		void Clear()
		{
			std::lock_guard lock(mutex_);
			pending_ = 0;
			current_.reset();
		}

		[[nodiscard]] std::shared_ptr<const LoadedMesh> Current() const
		{
			std::lock_guard lock(mutex_);
			return current_;
		}

	private:
		mutable std::mutex mutex_;
		inline static std::atomic<Request> next_ = 0;
		Request pending_ = 0;
		std::shared_ptr<const LoadedMesh> current_;
	};
}
