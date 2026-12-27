export module synodic.soul.raster:target;

import std;
import :types;

export enum class TargetColorSpace
{
	Linear,
	Srgb,
	Hdr10
};

export struct RenderTargetDescription
{
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	Format format = Format::Unknown;
	TargetColorSpace colorSpace = TargetColorSpace::Srgb;
	std::uint32_t samples = 1;
	// A nonzero identifier that distinguishes logical devices.
	std::uint64_t device = 0;
};

export struct RenderTargetLease
{
	std::uint64_t generation;
	std::uint32_t image;
	std::uint64_t serial;
	std::uint64_t tracker;
};

// GPU synchronization remains the caller's responsibility. Reuse an image only
// after its producer and consumer have finished accessing it.
export class RenderTargetLeases
{
public:
	RenderTargetLeases() : identity_(NextIdentity()) {}

	class Attachment
	{
	public:
		Attachment(const Attachment&) = delete;
		Attachment& operator=(const Attachment&) = delete;
		Attachment& operator=(Attachment&&) = delete;
		Attachment(Attachment&& other) noexcept :
			owner_(std::exchange(other.owner_, nullptr)),
			generation_(other.generation_), image_(other.image_) {}
		~Attachment()
		{
			if (owner_) {
				owner_->DetachImage(generation_, image_);
			}
		}

	private:
		friend class RenderTargetLeases;
		Attachment(RenderTargetLeases& owner, std::uint64_t generation, std::uint32_t image) :
			owner_(&owner), generation_(generation), image_(image) {}
		RenderTargetLeases* owner_;
		std::uint64_t generation_;
		std::uint32_t image_;
	};

	std::uint64_t Configure(const RenderTargetDescription& description, std::uint32_t imageCount)
	{
		const bool colorFormat = description.format == Format::RGBA ||
			description.format == Format::RGBA8_SRGB || description.format == Format::RGBA8_UNORM ||
			description.format == Format::RGBA16_FLOAT || description.format == Format::RGBA32_FLOAT ||
			description.format == Format::RGB10A2_UNORM;
		const bool colorSpace = description.colorSpace == TargetColorSpace::Linear ||
			description.colorSpace == TargetColorSpace::Srgb || description.colorSpace == TargetColorSpace::Hdr10;
		if (description.width == 0 || description.height == 0 || imageCount == 0 ||
			!colorFormat || !colorSpace ||
			!std::has_single_bit(description.samples) || description.samples > 64 ||
			description.device == 0) {
			throw std::invalid_argument("Invalid render target description");
		}

		std::scoped_lock lock(mutex_);
		if (nextGeneration_ == 0) {
			throw std::overflow_error("Render target generation exhausted");
		}
		generations_.push_back(Generation{nextGeneration_, description, std::vector<Image>(imageCount)});
		RetireCurrent();
		current_ = nextGeneration_++;
		return current_;
	}

	void Suspend()
	{
		std::scoped_lock lock(mutex_);
		RetireCurrent();
	}

	[[nodiscard]] std::optional<RenderTargetLease> Acquire()
	{
		std::scoped_lock lock(mutex_);
		if (current_ == 0) {
			return std::nullopt;
		}
		auto& generation = FindGeneration(current_);
		for (std::size_t index = 0; index < generation.images.size(); ++index) {
			auto& image = generation.images[index];
			if (image.state == State::Available) {
				if (image.serial == std::numeric_limits<std::uint64_t>::max()) {
					throw std::overflow_error("Render target lease exhausted");
				}
				image.state = State::Acquired;
				return RenderTargetLease{current_, static_cast<std::uint32_t>(index), ++image.serial, identity_};
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] RenderTargetDescription Description(const RenderTargetLease& lease)
	{
		std::scoped_lock lock(mutex_);
		auto& generation = FindGeneration(lease.generation);
		auto& image = FindImage(generation, lease);
		if (image.state == State::Available) {
			throw std::logic_error("Render target lease is no longer active");
		}
		return generation.description;
	}

	[[nodiscard]] RenderTargetDescription AcquiredDescription(const RenderTargetLease& lease)
	{
		std::scoped_lock lock(mutex_);
		auto& generation = FindGeneration(lease.generation);
		auto& image = FindImage(generation, lease);
		if (image.state != State::Acquired) {
			throw std::logic_error("Render target lease is not acquired");
		}
		return generation.description;
	}

	[[nodiscard]] Attachment AttachImage(const RenderTargetLease& lease)
	{
		std::scoped_lock lock(mutex_);
		auto& image = FindImage(FindGeneration(lease.generation), lease);
		if (image.state != State::Acquired || image.attached) {
			throw std::logic_error("Render target image cannot be attached");
		}
		image.attached = true;
		return Attachment(*this, lease.generation, lease.image);
	}

	void BeginDetachImage(std::uint64_t generation, std::uint32_t imageIndex)
	{
		std::scoped_lock lock(mutex_);
		auto& images = FindGeneration(generation).images;
		if (imageIndex >= images.size() || !images[imageIndex].attached ||
			images[imageIndex].state != State::Available) {
			throw std::logic_error("Render target image is still in use or not attached");
		}
		images[imageIndex].state = State::Detaching;
	}

	void Publish(const RenderTargetLease& lease)
	{
		Transition(lease, State::Acquired, State::Ready);
	}

	void Present(const RenderTargetLease& lease)
	{
		Transition(lease, State::Ready, State::Presenting);
	}

	void Cancel(const RenderTargetLease& lease)
	{
		Transition(lease, State::Acquired, State::Available);
	}

	void Discard(const RenderTargetLease& lease)
	{
		Transition(lease, State::Ready, State::Available);
	}

	void Release(const RenderTargetLease& lease)
	{
		Transition(lease, State::Presenting, State::Available);
	}

	[[nodiscard]] std::vector<std::uint64_t> CollectRetired()
	{
		std::scoped_lock lock(mutex_);
		std::vector<std::uint64_t> retired;
		retired.reserve(generations_.size());
		for (auto it = generations_.begin(); it != generations_.end();) {
			if (it->id != current_ && std::ranges::all_of(it->images, [](const Image& image) {
				return image.state == State::Available && !image.attached;
			})) {
				retired.push_back(it->id);
				it = generations_.erase(it);
			} else {
				++it;
			}
		}
		return retired;
	}

private:
	void DetachImage(std::uint64_t generation, std::uint32_t imageIndex)
	{
		std::scoped_lock lock(mutex_);
		auto& image = FindGeneration(generation).images.at(imageIndex);
		image.attached = false;
		if (image.state == State::Detaching) {
			image.state = State::Available;
		}
	}

	static std::uint64_t NextIdentity()
	{
		auto identity = nextIdentity_.load(std::memory_order_relaxed);
		do {
			if (identity == std::numeric_limits<std::uint64_t>::max()) {
				throw std::overflow_error("Render target tracker identifiers exhausted");
			}
		} while (!nextIdentity_.compare_exchange_weak(
			identity, identity + 1, std::memory_order_relaxed));
		return identity;
	}

	enum class State { Available, Acquired, Ready, Presenting, Detaching };
	struct Image {
		State state = State::Available;
		std::uint64_t serial = 0;
		bool attached = false;
	};
	struct Generation {
		std::uint64_t id;
		RenderTargetDescription description;
		std::vector<Image> images;
	};

	void RetireCurrent()
	{
		current_ = 0;
	}

	Generation& FindGeneration(std::uint64_t id)
	{
		auto it = std::ranges::find(generations_, id, &Generation::id);
		if (it == generations_.end()) {
			throw std::logic_error("Unknown render target generation");
		}
		return *it;
	}

	Image& FindImage(Generation& generation, const RenderTargetLease& lease)
	{
		if (lease.tracker != identity_) {
			throw std::logic_error("Render target lease belongs to another tracker");
		}
		if (lease.image >= generation.images.size()) {
			throw std::logic_error("Unknown render target image");
		}
		auto& image = generation.images[lease.image];
		if (lease.serial != image.serial) {
			throw std::logic_error("Stale render target lease");
		}
		return image;
	}

	void Transition(const RenderTargetLease& lease, State from, State to)
	{
		std::scoped_lock lock(mutex_);
		auto& generation = FindGeneration(lease.generation);
		auto& image = FindImage(generation, lease);
		if (image.state != from) {
			throw std::logic_error("Invalid render target lease transition");
		}
		image.state = to;
	}

	inline static std::atomic<std::uint64_t> nextIdentity_{1};
	const std::uint64_t identity_;
	std::mutex mutex_;
	std::list<Generation> generations_;
	std::uint64_t current_ = 0;
	std::uint64_t nextGeneration_ = 1;
};
