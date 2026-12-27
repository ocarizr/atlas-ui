/** @file @brief Immutable per-generation source and project-service capability snapshots. */
#include "domain_state.hpp"
#include <atlas/diagnostics/services.hpp>

namespace atlas::scripting
{
/// @brief Copy catalog metadata while sharing immutable owned source bytes between generations.
std::shared_ptr<const detail::execution_bindings> domain::impl::snapshot() const
{
    auto catalog = sources;
    auto bindings = std::make_shared<detail::execution_bindings>();
    bindings->source = [catalog](std::string_view identity)
    {
        const auto found = catalog->find(identity);
        if (found == catalog->end())
        {
            return detail::module_source{};
        }

        return detail::module_source{found->second->text, found->second->source_name};
    };
    auto retained_services = services;
    bindings->service = [retained_services, destinations = destinations](
                            std::string_view name, std::span<const mvvm::value> arguments)
    {
        using response_type =
            script_result<std::vector<mvvm::value>>; ///< Host preflight or implementation refusal.
        const auto found = retained_services->find(name);
        if (found == retained_services->end())
        {
            return response_type::failure();
        }

        const auto& service = found->second;
        if (arguments.size() != service.parameters.size())
        {
            return response_type::failure();
        }

        for (std::size_t i = 0; i < arguments.size(); ++i)
        {
            if (mvvm::type_of(arguments[i]) != service.parameters[i])
            {
                return response_type::failure();
            }
        }

        diagnostics::operation_measurement scope{destinations,
                                                 {"script.service.call", "script.cpu"}};
        auto response = service.implementation->invoke(arguments);

        if (const auto* failure = response.error_if())
        {
            scope.fail();
            return response_type::failure(script_failure{script_error::service, *failure});
        }

        auto& result = *response.value_if();
        if (result.size() != service.results.size())
        {
            scope.fail();
            return response_type::failure();
        }

        for (std::size_t i = 0; i < result.size(); ++i)
        {
            if (mvvm::type_of(result[i]) != service.results[i])
            {
                scope.fail();
                return response_type::failure();
            }
        }

        return response_type::success(std::move(result));
    };
    return bindings;
}

/// @brief Registration supplies no engine-specific simulation or application authority.
bool domain::register_service(service_definition service)
{
    if (!valid() || !mvvm::validate_text(service.name, 128))
    {
        return false;
    }

    if (service.name.empty() || !service.implementation || service.parameters.size() > 32 ||
        service.results.size() > 32 || impl_->services->size() >= 64 ||
        impl_->services->contains(service.name))
    {
        return false;
    }

    const auto name = service.name;
    auto next = std::make_shared<impl::service_catalog>(*impl_->services);
    next->emplace(name, std::move(service));
    impl_->services = std::move(next);
    return true;
}
} // namespace atlas::scripting
