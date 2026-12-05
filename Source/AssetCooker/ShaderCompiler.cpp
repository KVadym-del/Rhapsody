#include "ShaderCompiler.hpp"

#include <FastIO.hpp>
#include <FileIO.hpp>
#include <Log.hpp>

#if defined(_WIN32)
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#include <windows.h>
	#include <d3dcompiler.h>
#endif

#include <dxcapi.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace Rhapsody::AssetCooker
{
	using namespace Assets;

	namespace
	{
		using Log::Category;

		template <typename T>
		class ComRef
		{
		public:
			ComRef() noexcept = default;
			~ComRef() noexcept { reset(); }

			ComRef(const ComRef&) = delete;
			ComRef& operator=(const ComRef&) = delete;

			ComRef(ComRef&& other) noexcept : m_ptr{ std::exchange(other.m_ptr, nullptr) } {}
			ComRef& operator=(ComRef&& other) noexcept
			{
				if (this != &other)
				{
					reset();
					m_ptr = std::exchange(other.m_ptr, nullptr);
				}
				return *this;
			}

			void reset() noexcept
			{
				if (m_ptr)
				{
					m_ptr->Release();
					m_ptr = nullptr;
				}
			}

			[[nodiscard]] T*   get() const noexcept { return m_ptr; }
			[[nodiscard]] T*   operator->() const noexcept { return m_ptr; }
			[[nodiscard]] T**  put() noexcept { reset(); return &m_ptr; }
			[[nodiscard]] void** put_void() noexcept { return reinterpret_cast<void**>(put()); }
			explicit operator bool() const noexcept { return m_ptr != nullptr; }

		private:
			T* m_ptr{};
		};

		[[nodiscard]] std::wstring widen(std::string_view text)
		{
			return std::filesystem::path{ std::u8string{ text.begin(), text.end() } }.wstring();
		}

		[[nodiscard]] std::filesystem::path absolute_normal(const std::filesystem::path& path)
		{
			std::error_code error{};
			auto absolute{ std::filesystem::absolute(path, error) };
			return (error ? path : absolute).lexically_normal();
		}

		void add_dependency(std::vector<std::filesystem::path>& dependencies, const std::filesystem::path& path)
		{
			const auto normalized{ absolute_normal(path) };
			if (std::ranges::find(dependencies, normalized) == dependencies.end())
			{
				dependencies.push_back(normalized);
			}
		}

		[[nodiscard]] std::string_view stage_prefix(ShaderStage stage) noexcept
		{
			switch (stage)
			{
				case ShaderStage::Vertex:         return "vs";
				case ShaderStage::Fragment:       return "ps";
				case ShaderStage::Compute:        return "cs";
				case ShaderStage::Geometry:       return "gs";
				case ShaderStage::TessControl:    return "hs";
				case ShaderStage::TessEvaluation: return "ds";
				case ShaderStage::Mesh:           return "ms";
				case ShaderStage::Task:           return "as";
				case ShaderStage::Unknown:        break;
			}
			return {};
		}

		class RecordingIncludeHandler final : public IDxcIncludeHandler
		{
		public:
			RecordingIncludeHandler(IDxcIncludeHandler* inner, std::vector<std::filesystem::path>& dependencies) noexcept
				: m_inner{ inner }
				, m_dependencies{ dependencies }
			{}

			HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR filename, IDxcBlob** include) override
			{
				const HRESULT result{ m_inner->LoadSource(filename, include) };
				if (SUCCEEDED(result) && filename)
				{
					add_dependency(m_dependencies, std::filesystem::path{ filename });
				}
				return result;
			}

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
			{
				if (!object)
				{
					return E_POINTER;
				}

				if (riid == __uuidof(IDxcIncludeHandler) || riid == __uuidof(IUnknown))
				{
					*object = static_cast<IDxcIncludeHandler*>(this);
					AddRef();
					return S_OK;
				}

				*object = nullptr;
				return E_NOINTERFACE;
			}

			ULONG STDMETHODCALLTYPE AddRef() override { return ++m_refs; }
			ULONG STDMETHODCALLTYPE Release() override { return --m_refs; }

		private:
			IDxcIncludeHandler*                 m_inner;
			std::vector<std::filesystem::path>& m_dependencies;
			std::atomic<ULONG>                  m_refs{ 1 };
		};

#if defined(_WIN32)
		class FxcIncludeHandler final : public ID3DInclude
		{
		public:
			FxcIncludeHandler(std::filesystem::path root_directory, std::span<const std::filesystem::path> search, std::vector<std::filesystem::path>& dependencies)
				: m_root_directory{ std::move(root_directory) }
				, m_search{ search }
				, m_dependencies{ dependencies }
			{}

			HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override
			{
				std::vector<std::filesystem::path> directories{};

				if (const auto it{ m_open.find(parent) }; parent && it != m_open.end())
				{
					directories.push_back(it->second.path.parent_path());
				}
				else
				{
					directories.push_back(m_root_directory);
				}

				directories.insert(directories.end(), m_search.begin(), m_search.end());

				for (const std::filesystem::path& directory : directories)
				{
					const std::filesystem::path candidate{ directory / std::filesystem::path{ std::u8string{ reinterpret_cast<const char8_t*>(name) } } };

					std::error_code error{};
					if (!std::filesystem::is_regular_file(candidate, error))
					{
						continue;
					}

					auto contents{ FastIO::read(candidate) };
					if (!contents)
					{
						return E_FAIL;
					}

					add_dependency(m_dependencies, candidate);

					OpenFile file{ .path = candidate, .bytes = std::move(*contents) };
					const void* key{ file.bytes.data() };
					*bytes = static_cast<UINT>(file.bytes.size());
					*data = key;
					m_open.emplace(key, std::move(file));
					return S_OK;
				}

				return E_FAIL;
			}

			HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override
			{
				m_open.erase(data);
				return S_OK;
			}

		private:
			struct OpenFile
			{
				std::filesystem::path path{};
				FastIO::FileData      bytes{};
			};

			std::filesystem::path                        m_root_directory;
			std::span<const std::filesystem::path>       m_search;
			std::vector<std::filesystem::path>&          m_dependencies;
			std::unordered_map<const void*, OpenFile>    m_open{};
		};
#endif
	}

	struct ShaderCompiler::Impl
	{
		ComRef<IDxcUtils>          utils{};
		ComRef<IDxcCompiler3>      compiler{};
		ComRef<IDxcIncludeHandler> default_include_handler{};
		std::mutex                 mutex{};
	};

	ShaderCompiler::ShaderCompiler()
		: m_impl{ std::make_unique<Impl>() }
	{}

	ShaderCompiler::~ShaderCompiler() noexcept = default;

	Result<std::unique_ptr<ShaderCompiler>> ShaderCompiler::create()
	{
		std::unique_ptr<ShaderCompiler> compiler{ new ShaderCompiler{} };
		Impl& impl{ *compiler->m_impl };

		if (FAILED(DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils), impl.utils.put_void())) ||
			FAILED(DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), impl.compiler.put_void())) ||
			FAILED(impl.utils->CreateDefaultIncludeHandler(impl.default_include_handler.put())))
		{
			return make_error(ErrorCode::SHADER_COMPILE_FAILED, "cannot create DXC instances (is dxcompiler.dll next to the executable?)");
		}

		UINT32      major{}, minor{}, commits{};
		std::string commit{};

		ComRef<IDxcVersionInfo> version{};
		if (SUCCEEDED(impl.compiler->QueryInterface(__uuidof(IDxcVersionInfo), version.put_void())))
		{
			(void)version->GetVersion(&major, &minor);
		}

		ComRef<IDxcVersionInfo2> version2{};
		if (SUCCEEDED(impl.compiler->QueryInterface(__uuidof(IDxcVersionInfo2), version2.put_void())))
		{
			char* hash{};
			if (SUCCEEDED(version2->GetCommitInfo(&commits, &hash)) && hash)
			{
				commit = hash;
				CoTaskMemFree(hash);
			}
		}

#if defined(_WIN32)
		constexpr u32 FXC_VERSION{ D3D_COMPILER_VERSION };
#else
		constexpr u32 FXC_VERSION{ 0 };
#endif

		compiler->m_version_string = fmt::format("dxc {}.{} ({}), fxc {}", major, minor, commit.empty() ? "unknown" : commit, FXC_VERSION);
		compiler->m_version_hash = Hasher{}.add(major).add(minor).add(commits).add_string(commit).add(FXC_VERSION).finish();

		RH_LOG_INFO(Category::Assets, "shader compiler: {}", compiler->m_version_string);
		return compiler;
	}

	Result<ShaderCompileOutput> ShaderCompiler::compile(
		const ShaderRequest&                   request,
		const std::filesystem::path&           source,
		std::span<const std::filesystem::path> include_directories
	)
	{
		const ShaderStage      stage{ request.resolved_stage() };
		const std::string_view prefix{ stage_prefix(stage) };

		if (prefix.empty())
		{
			return make_error_fmt(ErrorCode::SHADER_STAGE_BIT_INVALID, "cannot infer the shader stage of '{}'; name it like Foo.vs.hlsl or set ShaderRequest::stage", request.path);
		}

		auto text{ FastIO::read(source) };
		if (!text)
		{
			return make_error_fmt(ErrorCode::SHADER_LOAD_FAILED, "cannot read shader source '{}': {:s}", source.string(), text.error());
		}

		ShaderCompileOutput output{};
		add_dependency(output.dependencies, source);

		// -------------------------------------------------------------------------------------
		// DXBC: FXC, shader model 5.0
		// -------------------------------------------------------------------------------------
		if (request.target == ShaderTarget::DXBC)
		{
#if defined(_WIN32)
			if (stage == ShaderStage::Mesh || stage == ShaderStage::Task)
			{
				return make_error_fmt(ErrorCode::SHADER_COMPILE_FAILED, "'{}': mesh / task shaders need DXIL, not DXBC", request.path);
			}

			std::vector<D3D_SHADER_MACRO> macros{};
			for (const ShaderDefine& define : request.defines)
			{
				macros.push_back({ define.name.c_str(), define.value.c_str() });
			}
			macros.push_back({ nullptr, nullptr });

			const std::string profile{ fmt::format("{}_5_0", prefix) };
			const std::string source_name{ source.string() };

			UINT flags{ request.optimize ? static_cast<UINT>(D3DCOMPILE_OPTIMIZATION_LEVEL3) : static_cast<UINT>(D3DCOMPILE_SKIP_OPTIMIZATION) };
			if (request.debug_info)
			{
				flags |= D3DCOMPILE_DEBUG;
			}

			FxcIncludeHandler includes{ absolute_normal(source).parent_path(), include_directories, output.dependencies };

			ID3DBlob* code{};
			ID3DBlob* errors{};

			const HRESULT result{ D3DCompile(
				text->data(), text->size(), source_name.c_str(), macros.data(), &includes,
				request.entry_point.c_str(), profile.c_str(), flags, 0, &code, &errors) };

			ComRef<ID3DBlob> code_ref{};
			ComRef<ID3DBlob> errors_ref{};
			*code_ref.put() = code;
			*errors_ref.put() = errors;

			if (errors_ref && errors_ref->GetBufferSize() > 0)
			{
				output.warnings.assign(static_cast<const char*>(errors_ref->GetBufferPointer()), errors_ref->GetBufferSize());
			}

			if (FAILED(result) || !code_ref)
			{
				return make_error_fmt(ErrorCode::SHADER_COMPILE_FAILED, "fxc {} '{}':\n{}", profile, request.path, output.warnings);
			}

			const auto* bytes{ static_cast<const std::byte*>(code_ref->GetBufferPointer()) };
			output.bytecode.assign(bytes, bytes + code_ref->GetBufferSize());
			return output;
#else
			return make_error(ErrorCode::SHADER_COMPILE_FAILED, "DXBC (FXC) is only available on Windows");
#endif
		}

		// -------------------------------------------------------------------------------------
		// DXIL / SPIR-V: DXC
		// -------------------------------------------------------------------------------------
		u32 major{ request.shader_model_major };
		u32 minor{ request.shader_model_minor };

		if ((stage == ShaderStage::Mesh || stage == ShaderStage::Task) && (major * 10 + minor) < 65)
		{
			major = 6;
			minor = 5;
		}

		const std::wstring source_name{ absolute_normal(source).wstring() };
		const std::wstring entry{ widen(request.entry_point) };
		const std::wstring profile{ widen(fmt::format("{}_{}_{}", prefix, major, minor)) };

		std::vector<std::wstring> arguments{
			source_name,
			L"-E", entry,
			L"-T", profile,
			L"-HV", L"2021",
			request.optimize ? L"-O3" : L"-Od",
		};

		for (const std::filesystem::path& directory : include_directories)
		{
			arguments.emplace_back(L"-I");
			arguments.emplace_back(absolute_normal(directory).wstring());
		}

		for (const ShaderDefine& define : request.defines)
		{
			arguments.emplace_back(L"-D");
			arguments.emplace_back(widen(fmt::format("{}={}", define.name, define.value)));
		}

		if (request.target == ShaderTarget::SPIRV)
		{
			arguments.insert(arguments.end(), {
				L"-spirv",
				L"-fspv-target-env=vulkan1.2",
				L"-fvk-s-shift", std::to_wstring(request.vk_shifts.sampler), L"all",
				L"-fvk-t-shift", std::to_wstring(request.vk_shifts.texture), L"all",
				L"-fvk-b-shift", std::to_wstring(request.vk_shifts.constant_buffer), L"all",
				L"-fvk-u-shift", std::to_wstring(request.vk_shifts.storage), L"all",
			});

			if (request.debug_info)
			{
				arguments.emplace_back(L"-Zi");
			}
		}
		else if (request.debug_info)
		{
			arguments.insert(arguments.end(), { L"-Zi", L"-Qembed_debug" });
		}
		else
		{
			arguments.insert(arguments.end(), { L"-Qstrip_debug", L"-Qstrip_reflect" });
		}

		std::vector<LPCWSTR> argument_pointers{};
		for (const std::wstring& argument : arguments)
		{
			argument_pointers.push_back(argument.c_str());
		}

		const DxcBuffer buffer{ .Ptr = text->data(), .Size = text->size(), .Encoding = DXC_CP_UTF8 };

		std::scoped_lock lock{ m_impl->mutex };

		RecordingIncludeHandler includes{ m_impl->default_include_handler.get(), output.dependencies };

		ComRef<IDxcResult> result{};
		if (FAILED(m_impl->compiler->Compile(&buffer, argument_pointers.data(), static_cast<UINT32>(argument_pointers.size()), &includes, __uuidof(IDxcResult), result.put_void())))
		{
			return make_error_fmt(ErrorCode::SHADER_COMPILE_FAILED, "dxc failed to run for '{}'", request.path);
		}

		ComRef<IDxcBlobUtf8> errors{};
		if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8), errors.put_void(), nullptr)) && errors && errors->GetStringLength() > 0)
		{
			output.warnings.assign(errors->GetStringPointer(), errors->GetStringLength());
		}

		HRESULT status{};
		(void)result->GetStatus(&status);

		ComRef<IDxcBlob> object{};
		if (FAILED(status) || FAILED(result->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob), object.put_void(), nullptr)) || !object || object->GetBufferSize() == 0)
		{
			return make_error_fmt(ErrorCode::SHADER_COMPILE_FAILED, "dxc {} '{}':\n{}", fmt::format("{}_{}_{}", prefix, major, minor), request.path, output.warnings);
		}

		const auto* bytes{ static_cast<const std::byte*>(object->GetBufferPointer()) };
		output.bytecode.assign(bytes, bytes + object->GetBufferSize());
		return output;
	}
}
