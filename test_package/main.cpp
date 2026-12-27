import std;
import synodic.honesty.runtime;
import synodic.periapsis;
import synodic.soul.core;

namespace instrument = peri::instrumentation;
namespace telemetry = honesty::instrumentation;

class RecordingReceiver
{
public:
	explicit RecordingReceiver(std::shared_ptr<telemetry::LogReceiver> logs) : logs_(std::move(logs)) {}
	void Record(const instrument::Event& event)
	{
		events.push_back(event);
		logs_->Record(event);
	}
	void Start(const instrument::Event& event, std::uint64_t token) { logs_->Start(event, token); }
	void Cancel(std::uint64_t token) noexcept { logs_->Cancel(token); }
	void Complete(const telemetry::CompletedScope& scope)
	{
		scopes.push_back(scope);
		logs_->Complete(scope);
	}
	void ReportError(std::exception_ptr error) noexcept
	{
		completionError = error;
		logs_->ReportError(std::move(error));
	}
	void Flush() { logs_->Flush(); }

	std::vector<instrument::Event> events;
	std::vector<telemetry::CompletedScope> scopes;
	std::exception_ptr completionError;

private:
	std::shared_ptr<telemetry::LogReceiver> logs_;
};

int main()
{
	static_assert(instrument::enabled == static_cast<bool>(EXPECTED_INSTRUMENTATION));
	Property<int> value(7);
	if (static_cast<int>(value) != 7)
		return 1;

	std::ostringstream output;
	auto sink = std::make_shared<honesty::log::OStream<std::mutex>>(output);
	auto logs = std::make_shared<telemetry::LogReceiver>(sink);
	auto recording = std::make_shared<RecordingReceiver>(logs);
	auto metrics = std::make_shared<telemetry::MetricReceiver>(recording, std::vector<double>{10});
	auto backend = std::make_shared<telemetry::Backend>(metrics);
	telemetry::SharedInstrumentationBinding binding(backend);
	auto direct = std::make_shared<telemetry::InstrumentationService<cppaste::OwnedDirectService<telemetry::Backend>>>(
		cppaste::OwnedDirectService(backend));
	auto shared = std::make_shared<telemetry::InstrumentationService<telemetry::SharedInstrumentationBinding>>(binding);
	instrument::Writer writer(direct);
	instrument::Writer selected(shared);
	instrument::SetDefault([binding] { return telemetry::MakeDefault(binding); });
	auto logger = honesty::log::RootLogger().CreateLogger("soul.consumer");
	logger.SetSink(sink.get());
	logger.Info("native logging");
	peri::ThreadLocal<int> local;
	(void)local.Get();
	writer.Counter([] { return instrument::Event{.name = "requests", .value = 1, .unit = "count"}; });
	selected.Marker([] { return instrument::Event{.name = "selected"}; });
	{
		auto outer = writer.Scope([] { return instrument::Event{.name = "outer"}; });
		auto inner = writer.Scope([&] {
			return instrument::Event{.name = "inner", .parent_scope = outer.Token()};
		});
		writer.Log([&] {
			return instrument::Event{.name = "nested", .message = "nested log", .parent_scope = inner.Token()};
		});
	}
	instrument::SetDefault([] { return std::shared_ptr<const instrument::NativeHandle>{}; });
	peri::ThreadLocal<long> withoutDefault;
	(void)withoutDefault.Get();
	direct->Shutdown();

	if (output.str().find("native logging") == std::string::npos || recording->completionError)
		return 2;
	const auto snapshot = metrics->Snapshot();
	if constexpr (instrument::enabled)
	{
		if (recording->events.size() != 4 || recording->scopes.size() != 2 || snapshot.series.size() != 1
			|| snapshot.series[0].name != "requests" || snapshot.series[0].value != 1)
			return 3;
		if (recording->events[0].name != "periapsis.thread_local.initialized"
			|| recording->events[1].name != "requests" || recording->events[2].name != "selected"
			|| recording->events[3].name != "nested")
			return 4;
		if (recording->scopes[0].event.name != "inner" || recording->scopes[1].event.name != "outer"
			|| recording->scopes[0].event.parent_scope != recording->scopes[1].token
			|| recording->events[3].parent_scope != recording->scopes[0].token)
			return 5;
	}
	else if (!recording->events.empty() || !recording->scopes.empty() || !snapshot.series.empty())
		return 6;
	return 0;
}
