#include <vulkan/vulkan.h>
#include <QApplication>
#include <QGuiApplication>
#include <QImage>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QTimer>
#include <QVulkanInstance>
#include <QVBoxLayout>
#include <QWidget>
#include <QtQuick/qsgtexture_platform.h>

import std;
import vulkan;
import synodic.soul.core;
import synodic.soul.raster;
import synodic.soul.raster.backend.vulkan;
import synodic.soul.scheduler.backend.passthrough;
import synodic.honesty.test;

using namespace honesty::test;
using namespace honesty::test::literals;

namespace
{
	class ImageItem final : public QQuickItem {
	public:
		explicit ImageItem(VkImage image, VkPhysicalDevice physical, VkDevice device, VkQueue queue,
			QQuickItem* parent) : QQuickItem(parent), image_(image), physical_(physical), device_(device), queue_(queue)
		{
			setFlag(ItemHasContents);
		}

	protected:
		QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override
		{
			auto* node = static_cast<QSGSimpleTextureNode*>(oldNode);
			if (!node) {
				auto* renderer = window()->rendererInterface();
				auto* physical = static_cast<VkPhysicalDevice*>(
					renderer->getResource(window(), QSGRendererInterface::PhysicalDeviceResource));
				auto* device = static_cast<VkDevice*>(
					renderer->getResource(window(), QSGRendererInterface::DeviceResource));
				auto* queue = static_cast<VkQueue*>(
					renderer->getResource(window(), QSGRendererInterface::CommandQueueResource));
				if (!physical || !device || !queue || *physical != physical_ || *device != device_ || *queue != queue_)
					return nullptr;
				node = new QSGSimpleTextureNode;
				auto* texture = QNativeInterface::QSGVulkanTexture::fromNative(
					image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, window(), QSize(16, 16));
				if (!texture) {
					delete node;
					return nullptr;
				}
				node->setTexture(texture);
				node->setOwnsTexture(true);
			}
			node->setRect(boundingRect());
			return node;
		}

	private:
		VkImage image_;
		VkPhysicalDevice physical_;
		VkDevice device_;
		VkQueue queue_;
	};

	std::uint32_t FindMemoryType(vk::PhysicalDevice physical, std::uint32_t bits)
	{
		const auto properties = physical.getMemoryProperties();
		for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
			if ((bits & (1u << i)) &&
				(properties.memoryTypes[i].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)) {
				return i;
			}
		}
		throw std::runtime_error("No compatible Vulkan memory type");
	}

	Suite SUITE("qt_vulkan_device", [](const Fixture&) -> Generator {
		co_yield "uses_soul_device"_test = [](const Requirements& requirements) {
			int argc = 1;
			char name[] = "soul-qt-device-test";
			char* argv[] = {name, nullptr};
			QGuiApplication application(argc, argv);
			QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);

			Property<std::uint32_t> threadCount(1);
			PassthroughSchedulerBackend scheduler(threadCount);
			VulkanRasterBackend<PassthroughSchedulerBackend> raster(scheduler);
			const auto instanceHandle = reinterpret_cast<VkInstance>(raster.InstanceHandle());
			const auto physical = static_cast<VkPhysicalDevice>(raster.PhysicalDeviceHandle());
			const auto device = static_cast<VkDevice>(raster.DeviceHandle());
			const auto family = raster.GraphicsQueueFamily();
			const auto queue = static_cast<VkQueue>(raster.DeviceHandle().getQueue(family, 0));

			vk::ImageCreateInfo imageInfo;
			imageInfo.imageType = vk::ImageType::e2D;
			imageInfo.format = vk::Format::eR8G8B8A8Unorm;
			imageInfo.extent = vk::Extent3D{16, 16, 1};
			imageInfo.mipLevels = 1;
			imageInfo.arrayLayers = 1;
			imageInfo.samples = vk::SampleCountFlagBits::e1;
			imageInfo.tiling = vk::ImageTiling::eOptimal;
			imageInfo.usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
			vk::UniqueDeviceMemory memory;
			auto image = raster.DeviceHandle().createImageUnique(imageInfo);
			const auto imageRequirements = raster.DeviceHandle().getImageMemoryRequirements(*image);
			vk::MemoryAllocateInfo allocation;
			allocation.allocationSize = imageRequirements.size;
			allocation.memoryTypeIndex = FindMemoryType(raster.PhysicalDeviceHandle(), imageRequirements.memoryTypeBits);
			memory = raster.DeviceHandle().allocateMemoryUnique(allocation);
			raster.DeviceHandle().bindImageMemory(*image, *memory, 0);

			vk::ImageViewCreateInfo viewInfo;
			viewInfo.image = *image;
			viewInfo.viewType = vk::ImageViewType::e2D;
			viewInfo.format = imageInfo.format;
			viewInfo.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
			auto view = raster.DeviceHandle().createImageViewUnique(viewInfo);
			ShaderSet shaders{};
			const auto pass = raster.CreateTargetPass(shaders, [](Entity) {}, imageInfo.format);
			auto leases = std::make_shared<RenderTargetLeases>();
			leases->Configure({16, 16, Format::RGBA8_UNORM, TargetColorSpace::Linear, 1,
				raster.DeviceIdentity()}, 1);
			const auto lease = leases->Acquire().value();
			const auto target = raster.CreateTarget(pass,
				{raster.DeviceHandle(), *image, *view, {16, 16}, imageInfo.format}, leases, lease);

			vk::CommandPoolCreateInfo poolInfo;
			poolInfo.queueFamilyIndex = family;
			auto pool = raster.DeviceHandle().createCommandPoolUnique(poolInfo);
			vk::CommandBufferAllocateInfo commandInfo;
			commandInfo.commandPool = *pool;
			commandInfo.level = vk::CommandBufferLevel::ePrimary;
			commandInfo.commandBufferCount = 1;
			auto commands = raster.DeviceHandle().allocateCommandBuffersUnique(commandInfo);
			commands[0]->begin(vk::CommandBufferBeginInfo{});
			CommandList draw;
			DrawMeshTasksCommand noDraw{};
			noDraw.groupCountX = 0;
			noDraw.groupCountY = 1;
			noDraw.groupCountZ = 1;
			draw.DrawMeshTasks(noDraw);
			raster.RecordTarget(pass, target, lease, *commands[0], vk::ImageLayout::eUndefined, draw);
			commands[0]->end();
			auto command = *commands[0];
			vk::SubmitInfo submit;
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &command;
			auto graphicsQueue = raster.DeviceHandle().getQueue(family, 0);
			graphicsQueue.submit(submit);
			graphicsQueue.waitIdle();
			leases->Publish(lease);
			leases->Present(lease);

			QVulkanInstance instance;
			instance.setVkInstance(instanceHandle);
			if (!instance.create()) {
				throw std::runtime_error("Qt could not use Soul's Vulkan instance");
			}

			std::atomic_bool matched = false;
			QImage captured;
			{
				QQuickWindow window;
				window.setVulkanInstance(&instance);
				window.setGraphicsDevice(QQuickGraphicsDevice::fromDeviceObjects(
					physical, device, static_cast<int>(family), 0));
				QObject::connect(&window, &QQuickWindow::beforeRendering, &window, [&] {
					auto* renderer = window.rendererInterface();
					auto* qtPhysical = static_cast<VkPhysicalDevice*>(
						renderer->getResource(&window, QSGRendererInterface::PhysicalDeviceResource));
					auto* qtDevice = static_cast<VkDevice*>(
						renderer->getResource(&window, QSGRendererInterface::DeviceResource));
					auto* qtQueue = static_cast<VkQueue*>(
						renderer->getResource(&window, QSGRendererInterface::CommandQueueResource));
					if (qtPhysical && qtDevice && qtQueue &&
						*qtPhysical == physical && *qtDevice == device && *qtQueue == queue) {
						matched = true;
					}
				}, Qt::DirectConnection);
				ImageItem item(static_cast<VkImage>(*image), physical, device, queue, window.contentItem());
				item.setSize(QSizeF(64, 64));
				window.resize(64, 64);
				window.show();
				QTimer::singleShot(1000, &application, [&] {
					captured = window.grabWindow();
					application.quit();
				});
				application.exec();
				window.close();
			}
			requirements.Expect(matched.load());
			requirements.Expect(!captured.isNull());
			if (!captured.isNull()) {
				const auto pixel = captured.pixelColor(captured.width() / 2, captured.height() / 2);
				requirements.Expect(pixel.red() < 10 && pixel.green() < 10 && pixel.blue() >= 45 &&
					pixel.blue() <= 58);
			}
			graphicsQueue.waitIdle();
			leases->Release(lease);
			raster.RemoveTarget(target);
		};
	});

	SuiteRegistrar _(SUITE);
}

bool DisplayQtTarget(std::uint64_t instanceHandle, vk::PhysicalDevice physical, vk::Device device,
	std::uint32_t family, vk::Image image, const std::function<bool(vk::CommandBuffer, bool)>& render,
	const std::function<void()>& frameSubmitted)
{
	int argc = 1;
	char name[] = "soul-qt-target-test";
	char* argv[] = {name, nullptr};
	QApplication application(argc, argv);
	QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
	QVulkanInstance instance;
	instance.setVkInstance(reinterpret_cast<VkInstance>(instanceHandle));
	if (!instance.create()) {
		throw std::runtime_error("Qt could not use Soul's Vulkan instance");
	}
	QImage captured;
	QImage cleared;
	std::atomic_uint matchedFrames = 0;
	std::atomic_uint renderedFrames = 0;
	std::atomic_bool drawMesh = true;
	std::exception_ptr renderError;
	bool matchedThisFrame = false;
	{
		QWidget host;
		auto* layout = new QVBoxLayout(&host);
		auto* window = new QQuickWindow;
		window->setVulkanInstance(&instance);
		window->setGraphicsDevice(QQuickGraphicsDevice::fromDeviceObjects(
			static_cast<VkPhysicalDevice>(physical), static_cast<VkDevice>(device), static_cast<int>(family), 0));
		QObject::connect(window, &QQuickWindow::beforeRendering, window, [&, window] {
			matchedThisFrame = false;
			auto* renderer = window->rendererInterface();
			auto* qtPhysical = static_cast<VkPhysicalDevice*>(
				renderer->getResource(window, QSGRendererInterface::PhysicalDeviceResource));
			auto* qtDevice = static_cast<VkDevice*>(
				renderer->getResource(window, QSGRendererInterface::DeviceResource));
			auto* qtQueue = static_cast<VkQueue*>(
				renderer->getResource(window, QSGRendererInterface::CommandQueueResource));
			if (qtPhysical && qtDevice && qtQueue &&
				*qtPhysical == static_cast<VkPhysicalDevice>(physical) &&
				*qtDevice == static_cast<VkDevice>(device) &&
				*qtQueue == static_cast<VkQueue>(device.getQueue(family, 0))) {
				matchedThisFrame = true;
				if (renderError)
					return;
				window->beginExternalCommands();
				try {
					auto* command = static_cast<VkCommandBuffer*>(
						renderer->getResource(window, QSGRendererInterface::CommandListResource));
					if (!command)
						throw std::runtime_error("Qt did not provide a Vulkan command buffer");
					if (render(vk::CommandBuffer(*command), drawMesh.load()))
						++renderedFrames;
					++matchedFrames;
				} catch (...) {
					renderError = std::current_exception();
				}
				window->endExternalCommands();
			}
		}, Qt::DirectConnection);
		QObject::connect(window, &QQuickWindow::afterFrameEnd, window, [&] {
			if (matchedThisFrame && !renderError) {
				try {
					frameSubmitted();
				} catch (...) {
					renderError = std::current_exception();
				}
			}
		}, Qt::DirectConnection);
		auto* item = new ImageItem(static_cast<VkImage>(image), static_cast<VkPhysicalDevice>(physical),
			static_cast<VkDevice>(device), static_cast<VkQueue>(device.getQueue(family, 0)), window->contentItem());
		item->setSize(QSizeF(64, 64));
		auto* container = QWidget::createWindowContainer(window, &host);
		container->setMinimumSize(64, 64);
		layout->addWidget(container);
		host.resize(128, 128);
		host.show();
		QTimer frames;
		frames.setInterval(16);
		QObject::connect(&frames, &QTimer::timeout, window, [window, item] {
			item->update();
			window->update();
		});
		frames.start();
		QTimer::singleShot(400, &application, [&] { drawMesh = false; });
		QTimer::singleShot(650, &application, [&, window] {
			cleared = window->grabWindow();
			drawMesh = true;
		});
		QTimer::singleShot(1000, &application, [&, window] {
			captured = window->grabWindow();
			application.quit();
		});
		application.exec();
		host.close();
	}
	if (renderError)
		std::rethrow_exception(renderError);
	if (matchedFrames.load() < 4 || renderedFrames.load() < 4 || captured.isNull() || cleared.isNull()) {
		return false;
	}

	const auto countRed = [](const QImage& image) {
		std::size_t red = 0;
		for (int y = 0; y < image.height(); ++y) {
			for (int x = 0; x < image.width(); ++x) {
				const auto pixel = image.pixelColor(x, y);
				if (pixel.red() > 15 && pixel.red() > pixel.blue()) {
					++red;
				}
			}
		}
		return red;
	};
	return countRed(captured) >= 30 && countRed(cleared) == 0;
}

#ifdef _WIN32
bool CaptureNativeWindow(void* handle)
{
	int argc = 1;
	char name[] = "soul-native-window-test";
	char* argv[] = {name, nullptr};
	QGuiApplication application(argc, argv);
	QImage captured;
	QTimer::singleShot(500, &application, [&] {
		auto* screen = QGuiApplication::primaryScreen();
		if (screen)
			captured = screen->grabWindow(reinterpret_cast<WId>(handle)).toImage();
		application.quit();
	});
	application.exec();
	std::size_t changed = 0;
	for (int y = captured.height() / 4; y < captured.height() * 4 / 5; ++y) {
		for (int x = captured.width() / 5; x < captured.width() * 4 / 5; ++x) {
			const auto pixel = captured.pixelColor(x, y);
			if (pixel.red() > 15 && 2 * pixel.red() > 3 * pixel.green() &&
				2 * pixel.red() > 3 * pixel.blue())
				++changed;
		}
	}
	return changed >= 4;
}
#endif
