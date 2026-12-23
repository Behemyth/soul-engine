import std;
import synodic.periapsis;
import synodic.soul.core;
import synodic.honesty.test;

using namespace honesty::test;
using namespace honesty::test::literals;

namespace
{
	struct FirstType : TypeID<FirstType> {};
	struct SecondType : TypeID<SecondType> {};

	Suite SUITE(
		"core_types",
		[](const Fixture&) -> Generator
		{
			co_yield "type_ids"_test = [](const Requirements& requirements)
			{
				requirements.Expect(FirstType::GetTypeID() == FirstType::GetTypeID());
				requirements.Expect(FirstType::GetTypeID() != SecondType::GetTypeID());
			};

			co_yield "property_callbacks"_test = [](const Requirements& requirements)
			{
				Property<int> property(1);
				int observed = 0;
				property.AddCallback([&](int value) { observed = value; });
				property = 42;
				requirements.Expect(static_cast<int>(property) == 42);
				requirements.Expect(observed == 42);
				observed = 0;
				property.Update();
				requirements.Expect(observed == 42);
			};
		});

	SuiteRegistrar _(SUITE);
}
