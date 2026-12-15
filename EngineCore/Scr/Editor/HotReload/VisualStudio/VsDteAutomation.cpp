#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include <shellapi.h>
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	namespace
	{
	bool VariantToDispatch(const VARIANT& v, IDispatch** outDisp);

	struct ScopedVariant
	{
		VARIANT v;
		ScopedVariant() { ::VariantInit(&v); }
		~ScopedVariant() { ::VariantClear(&v); }
	};

	struct ScopedBstr
	{
		BSTR value = nullptr;
		explicit ScopedBstr(const wchar_t* s) : value(::SysAllocString(s ? s : L"")) {}
		~ScopedBstr() { if (value) ::SysFreeString(value); }
		operator BSTR() const { return value; }
	};

	bool InvokeDispatchByName(IDispatch* disp, const wchar_t* name, WORD flags, VARIANT* outResult, VARIANT* args, UINT argCount, DISPID* namedArgs = nullptr, UINT namedArgCount = 0)
	{
		if (!disp || !name) return false;
		DISPID dispid = DISPID_UNKNOWN;
		LPOLESTR names[1] = { const_cast<LPOLESTR>(name) };
		HRESULT hr = disp->GetIDsOfNames(IID_NULL, names, 1, LOCALE_USER_DEFAULT, &dispid);
		if (FAILED(hr)) return false;

		DISPPARAMS dp{};
		dp.rgvarg = args;
		dp.cArgs = argCount;
		dp.rgdispidNamedArgs = namedArgs;
		dp.cNamedArgs = namedArgCount;
		EXCEPINFO ex{};
		UINT argErr = 0;
		if (outResult) ::VariantInit(outResult);
		hr = disp->Invoke(dispid, IID_NULL, LOCALE_USER_DEFAULT, flags, &dp, outResult, &ex, &argErr);
		if (FAILED(hr))
		{
			if (ex.bstrSource) ::SysFreeString(ex.bstrSource);
			if (ex.bstrDescription) ::SysFreeString(ex.bstrDescription);
			if (ex.bstrHelpFile) ::SysFreeString(ex.bstrHelpFile);
			return false;
		}
		if (ex.bstrSource) ::SysFreeString(ex.bstrSource);
		if (ex.bstrDescription) ::SysFreeString(ex.bstrDescription);
		if (ex.bstrHelpFile) ::SysFreeString(ex.bstrHelpFile);
		return true;
	}

	bool GetDispatchProperty(IDispatch* disp, const wchar_t* name, VARIANT* outResult)
	{
		return InvokeDispatchByName(disp, name, DISPATCH_PROPERTYGET, outResult, nullptr, 0);
	}
	}

	bool CallDispatchMethod(IDispatch* disp, const wchar_t* name, VARIANT* outResult, VARIANT* args, UINT argCount)
	{
		return InvokeDispatchByName(disp, name, DISPATCH_METHOD, outResult, args, argCount);
	}
	namespace
	{

	bool SetDispatchProperty(IDispatch* disp, const wchar_t* name, VARIANT* value)
	{
		if (!disp || !name || !value) return false;
		DISPID named = DISPID_PROPERTYPUT;
		return InvokeDispatchByName(disp, name, DISPATCH_PROPERTYPUT, nullptr, value, 1, &named, 1);
	}

	bool GetCollectionItemByName(IDispatch* disp, const wchar_t* itemName, IDispatch** outItem)
	{
		if (!disp || !itemName || !outItem) return false;
		*outItem = nullptr;
		VARIANT arg{};
		::VariantInit(&arg);
		arg.vt = VT_BSTR;
		arg.bstrVal = ::SysAllocString(itemName);
		ScopedVariant result;
		const bool ok = InvokeDispatchByName(disp, L"Item", DISPATCH_METHOD | DISPATCH_PROPERTYGET, &result.v, &arg, 1);
		::SysFreeString(arg.bstrVal);
		if (!ok) return false;
		return VariantToDispatch(result.v, outItem);
	}

	bool VariantToDispatch(const VARIANT& v, IDispatch** outDisp)
	{
		if (!outDisp) return false;
		*outDisp = nullptr;
		if (v.vt == VT_DISPATCH && v.pdispVal)
		{
			v.pdispVal->AddRef();
			*outDisp = v.pdispVal;
			return true;
		}
		if (v.vt == (VT_DISPATCH | VT_BYREF) && v.ppdispVal && *v.ppdispVal)
		{
			(*v.ppdispVal)->AddRef();
			*outDisp = *v.ppdispVal;
			return true;
		}
		return false;
	}

	bool VariantToLong(const VARIANT& v, long& outValue)
	{
		if (v.vt == VT_I4) { outValue = v.lVal; return true; }
		if (v.vt == VT_INT) { outValue = v.intVal; return true; }
		if (v.vt == VT_UI4) { outValue = static_cast<long>(v.ulVal); return true; }
		return false;
	}

	bool VariantToWString(const VARIANT& v, std::wstring& out)
	{
		if (v.vt == VT_BSTR && v.bstrVal)
		{
			out.assign(v.bstrVal, ::SysStringLen(v.bstrVal));
			return true;
		}
		return false;
	}

	bool GetCollectionCount(IDispatch* disp, long& outCount)
	{
		ScopedVariant v;
		if (!GetDispatchProperty(disp, L"Count", &v.v)) return false;
		return VariantToLong(v.v, outCount);
	}

	bool GetCollectionItem(IDispatch* disp, long index1Based, IDispatch** outItem)
	{
		if (!disp || !outItem) return false;
		*outItem = nullptr;
		VARIANT arg{};
		::VariantInit(&arg);
		arg.vt = VT_I4;
		arg.lVal = index1Based;
		ScopedVariant result;
		const bool ok = InvokeDispatchByName(disp, L"Item", DISPATCH_METHOD | DISPATCH_PROPERTYGET, &result.v, &arg, 1);
		::VariantClear(&arg);
		if (!ok) return false;
		return VariantToDispatch(result.v, outItem);
	}
	}

	bool TryGetRunningVsDteForSolution(const std::filesystem::path& solutionPath, IDispatch** outDte, std::string& outMessage)
	{
		if (!outDte) return false;
		*outDte = nullptr;
		const auto normalizedSolution = NormalizePathForCompare(solutionPath);
		if (normalizedSolution.empty())
		{
			outMessage = HR_U8("Solution パスが不正です。");
			return false;
		}

		IRunningObjectTable* rot = nullptr;
		IEnumMoniker* en = nullptr;
		IBindCtx* bindCtx = nullptr;
		bool found = false;

		if (FAILED(::GetRunningObjectTable(0, &rot)) || !rot || FAILED(::CreateBindCtx(0, &bindCtx)) || !bindCtx || FAILED(rot->EnumRunning(&en)) || !en)
		{
			outMessage = HR_U8("実行中の Visual Studio を列挙できませんでした。");
		}
		else
		{
			for (IMoniker* mk = nullptr; en->Next(1, &mk, nullptr) == S_OK; )
			{
				LPOLESTR displayName = nullptr;
				if (SUCCEEDED(mk->GetDisplayName(bindCtx, nullptr, &displayName)) && displayName)
				{
					std::wstring monikerName(displayName);
					::CoTaskMemFree(displayName);
					displayName = nullptr;
					if (monikerName.find(L"VisualStudio.DTE.") != std::wstring::npos)
					{
						IUnknown* unk = nullptr;
						if (SUCCEEDED(rot->GetObject(mk, &unk)) && unk)
						{
							IDispatch* dte = nullptr;
							if (SUCCEEDED(unk->QueryInterface(IID_IDispatch, reinterpret_cast<void**>(&dte))) && dte)
							{
								ScopedVariant vSolution;
								if (GetDispatchProperty(dte, L"Solution", &vSolution.v))
								{
									IDispatch* solutionDisp = nullptr;
									if (VariantToDispatch(vSolution.v, &solutionDisp) && solutionDisp)
									{
										ScopedVariant vFullName;
										std::wstring fullName;
										if (GetDispatchProperty(solutionDisp, L"FullName", &vFullName.v) && VariantToWString(vFullName.v, fullName))
										{
											const auto normalizedOpen = NormalizePathForCompare(fullName);
											if (!normalizedOpen.empty() && _wcsicmp(normalizedOpen.wstring().c_str(), normalizedSolution.wstring().c_str()) == 0)
											{
												*outDte = dte;
												dte = nullptr;
												found = true;
											}
										}
										solutionDisp->Release();
									}
								}
								if (dte) dte->Release();
							}
							unk->Release();
						}
					}
				}
				mk->Release();
				if (found) break;
			}
		}

		if (en) en->Release();
		if (bindCtx) bindCtx->Release();
		if (rot) rot->Release();

		if (!found)
		{
			outMessage = HR_U8("対象 Solution を開いている Visual Studio が見つかりませんでした。");
			return false;
		}
		outMessage = HR_U8("対象 Solution を開いている Visual Studio を検出しました。");
		return true;
	}
	bool TryGetTopLevelProjectByName(IDispatch* dte, const wchar_t* projectName, IDispatch** outProject)
	{
		if (!dte || !projectName || !outProject) return false;
		*outProject = nullptr;

		ScopedVariant vSolution;
		if (!GetDispatchProperty(dte, L"Solution", &vSolution.v)) return false;
		IDispatch* solutionDisp = nullptr;
		if (!VariantToDispatch(vSolution.v, &solutionDisp) || !solutionDisp) return false;

		ScopedVariant vProjects;
		bool ok = false;
		if (GetDispatchProperty(solutionDisp, L"Projects", &vProjects.v))
		{
			IDispatch* projects = nullptr;
			if (VariantToDispatch(vProjects.v, &projects) && projects)
			{
				long count = 0;
				if (GetCollectionCount(projects, count))
				{
					for (long i = 1; i <= count; ++i)
					{
						IDispatch* proj = nullptr;
						if (!GetCollectionItem(projects, i, &proj) || !proj) continue;
						ScopedVariant vName;
						std::wstring name;
						if (GetDispatchProperty(proj, L"Name", &vName.v) && VariantToWString(vName.v, name) && _wcsicmp(name.c_str(), projectName) == 0)
						{
							*outProject = proj;
							proj = nullptr;
							ok = true;
						}
						if (proj) proj->Release();
						if (ok) break;
					}
				}
				projects->Release();
			}
		}
		solutionDisp->Release();
		return ok;
	}
	namespace
	{

	bool TryGetProjectItemsDispatch(IDispatch* disp, IDispatch** outItems)
	{
		if (!disp || !outItems) return false;
		*outItems = nullptr;
		ScopedVariant vItems;
		if (!GetDispatchProperty(disp, L"ProjectItems", &vItems.v)) return false;
		return VariantToDispatch(vItems.v, outItems);
	}

	bool TryGetProjectFullPath(IDispatch* project, std::filesystem::path& outProjectPath)
	{
		outProjectPath.clear();
		if (!project) return false;

		const wchar_t* stringProps[] = { L"FullName", L"ProjectFile", L"FileName" };
		for (const wchar_t* prop : stringProps)
		{
			ScopedVariant v;
			std::wstring value;
			if (GetDispatchProperty(project, prop, &v.v) && VariantToWString(v.v, value) && !value.empty())
			{
				outProjectPath = std::filesystem::path(value);
				return true;
			}
		}

		ScopedVariant vDir;
		std::wstring projectDir;
		if (GetDispatchProperty(project, L"ProjectDirectory", &vDir.v) && VariantToWString(vDir.v, projectDir) && !projectDir.empty())
		{
			std::filesystem::path dir(projectDir);
			outProjectPath = dir / PROJECT_PLUGIN_NAME ".vcxproj";
			return true;
		}

		return false;
	}

	bool TryFindChildProjectItemByName(IDispatch* items, const wchar_t* itemName, IDispatch** outItem)
	{
		if (!items || !itemName || !outItem) return false;
		*outItem = nullptr;

		long count = 0;
		if (!GetCollectionCount(items, count)) return false;
		for (long i = 1; i <= count; ++i)
		{
			IDispatch* item = nullptr;
			if (!GetCollectionItem(items, i, &item) || !item) continue;

			ScopedVariant vName;
			std::wstring currentName;
			if (GetDispatchProperty(item, L"Name", &vName.v) && VariantToWString(vName.v, currentName) && _wcsicmp(currentName.c_str(), itemName) == 0)
			{
				*outItem = item;
				return true;
			}
			item->Release();
		}
		return false;
	}

	bool ProjectItemMatchesFile(IDispatch* item, const std::filesystem::path& normalizedTarget)
	{
		if (!item || normalizedTarget.empty()) return false;
		ScopedVariant vFileCount;
		long fileCount = 0;
		if (!(GetDispatchProperty(item, L"FileCount", &vFileCount.v) && VariantToLong(vFileCount.v, fileCount)))
			return false;

		for (long fi = 1; fi <= fileCount; ++fi)
		{
			VARIANT arg{};
			::VariantInit(&arg);
			arg.vt = VT_I4;
			arg.lVal = fi;
			ScopedVariant vFileName;
			const bool ok = InvokeDispatchByName(item, L"FileNames", DISPATCH_METHOD | DISPATCH_PROPERTYGET, &vFileName.v, &arg, 1);
			::VariantClear(&arg);
			std::wstring openName;
			if (!ok || !VariantToWString(vFileName.v, openName))
				continue;

			const auto normalizedOpen = NormalizePathForCompare(openName);
			if (!normalizedOpen.empty() && _wcsicmp(normalizedOpen.wstring().c_str(), normalizedTarget.wstring().c_str()) == 0)
				return true;
		}
		return false;
	}

	bool TryFindProjectItemByFileRecursive(IDispatch* items, const std::filesystem::path& normalizedTarget, IDispatch** outItem)
	{
		if (!items || !outItem) return false;
		*outItem = nullptr;

		long count = 0;
		if (!GetCollectionCount(items, count)) return false;
		for (long i = 1; i <= count; ++i)
		{
			IDispatch* item = nullptr;
			if (!GetCollectionItem(items, i, &item) || !item) continue;

			if (ProjectItemMatchesFile(item, normalizedTarget))
			{
				*outItem = item;
				return true;
			}

			IDispatch* childItems = nullptr;
			if (TryGetProjectItemsDispatch(item, &childItems) && childItems)
			{
				if (TryFindProjectItemByFileRecursive(childItems, normalizedTarget, outItem) && *outItem)
				{
					childItems->Release();
					item->Release();
					return true;
				}
				childItems->Release();
			}
			item->Release();
		}
		return false;
	}

	bool TryGetVsFiltersDispatch(IDispatch* disp, IDispatch** outFilters)
	{
		if (!disp || !outFilters) return false;
		*outFilters = nullptr;
		ScopedVariant vFilters;
		if (!GetDispatchProperty(disp, L"Filters", &vFilters.v)) return false;
		return VariantToDispatch(vFilters.v, outFilters);
	}

	bool TryGetVsFileConfigurationsDispatch(IDispatch* disp, IDispatch** outConfigs)
	{
		if (!disp || !outConfigs) return false;
		*outConfigs = nullptr;
		ScopedVariant vConfigs;
		if (!GetDispatchProperty(disp, L"FileConfigurations", &vConfigs.v)) return false;
		return VariantToDispatch(vConfigs.v, outConfigs);
	}

	bool ShouldExcludeCppFromDirectPluginBuild(const std::filesystem::path& projectDir,
		const std::filesystem::path& filePath)
	{
		(void)projectDir;
		(void)filePath;
		// obj_/cmp_/sys_/scn_ の .cpp は GeneratedObjectsCompileUnit.cpp へ集約せず、
		// ゲームプラグイン.vcxproj 側で個別コンパイルする。
		// ここで ExcludedFromBuild にすると、実行中に新規作成したECS/Scene/GameObjectの
		// Register_* 実体がリンクされなくなるため、常に false にする。
		return false;
	}


	bool TrySetVsFileExcludedFromBuild(IDispatch* fileItem, std::string& outMessage)
	{
		if (!fileItem)
		{
			outMessage = HR_U8("Visual Studio のファイル項目が無効です。");
			return false;
		}

		IDispatch* configs = nullptr;
		if (!TryGetVsFileConfigurationsDispatch(fileItem, &configs) || !configs)
		{
			outMessage = HR_U8("FileConfigurations を取得できませんでした。");
			return false;
		}

		long count = 0;
		if (!GetCollectionCount(configs, count) || count <= 0)
		{
			configs->Release();
			outMessage = HR_U8("FileConfigurations が空です。");
			return false;
		}

		bool anySet = false;
		for (long i = 1; i <= count; ++i)
		{
			IDispatch* cfg = nullptr;
			if (!GetCollectionItem(configs, i, &cfg) || !cfg) continue;
			VARIANT v{};
			::VariantInit(&v);
			v.vt = VT_BOOL;
			v.boolVal = VARIANT_TRUE;
			if (SetDispatchProperty(cfg, L"ExcludedFromBuild", &v))
			{
				anySet = true;
			}
			cfg->Release();
		}
		configs->Release();

		outMessage = anySet
			? HR_U8("Visual Studio 側の ClCompile を ExcludedFromBuild に設定しました。")
			: HR_U8("Visual Studio 側で ExcludedFromBuild を設定できませんでした。");
		return anySet;
	}

	bool TryResolveVsFilterOwnerForFileDirectory(IDispatch* project,
		const std::filesystem::path& filePath,
		IDispatch** outOwner,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		if (!project || !outOwner) return false;
		*outOwner = nullptr;

		fs::path projectPath;
		if (!TryGetProjectFullPath(project, projectPath) || projectPath.empty())
		{
			outMessage = HR_U8("Visual Studio プロジェクトのパスを取得できませんでした。");
			return false;
		}

		std::error_code ec;
		const fs::path projectDir = NormalizePathForCompare(projectPath.parent_path());
		const fs::path fileDir = NormalizePathForCompare(filePath.parent_path());
		if (projectDir.empty() || fileDir.empty())
		{
			outMessage = HR_U8("Visual Studio フィルタの解決対象パスが不正です。");
			return false;
		}

		fs::path relDir = fs::relative(fileDir, projectDir, ec);
		if (ec)
		{
			ec.clear();
			outMessage = HR_U8("プロジェクト相対のフィルタを解決できませんでした。");
			return false;
		}
		for (const auto& part : relDir)
		{
			const std::wstring s = part.native();
			if (s == L"..")
			{
				outMessage = HR_U8("プロジェクト外のファイルのため、VCFilter には登録しません。");
				return false;
			}
		}

		std::wstring fullFilterPath = relDir.wstring();
		std::replace(fullFilterPath.begin(), fullFilterPath.end(), L'/', L'\\');

		if (!fullFilterPath.empty() && fullFilterPath != L".")
		{
			IDispatch* rootFilters = nullptr;
			if (TryGetVsFiltersDispatch(project, &rootFilters) && rootFilters)
			{
				IDispatch* directFilter = nullptr;
				if (GetCollectionItemByName(rootFilters, fullFilterPath.c_str(), &directFilter) && directFilter)
				{
					rootFilters->Release();
					*outOwner = directFilter;
					outMessage = std::string(HR_U8("Visual Studio の既存VCFilterを使用しました: ")) + WideToUtf8(fullFilterPath);
					return true;
				}
				rootFilters->Release();
			}
		}

		project->AddRef();
		IDispatch* currentOwner = project;
		if (relDir.empty() || relDir == L".")
		{
			*outOwner = currentOwner;
			return true;
		}

		for (const auto& part : relDir)
		{
			const std::wstring filterName = part.native();
			if (filterName.empty() || filterName == L".") continue;

			IDispatch* filters = nullptr;
			if (!TryGetVsFiltersDispatch(currentOwner, &filters) || !filters)
			{
				currentOwner->Release();
				outMessage = std::string(HR_U8("Visual Studio の Filters コレクションへアクセスできませんでした: ")) + WideToUtf8(filterName);
				return false;
			}

			IDispatch* child = nullptr;
			if (!GetCollectionItemByName(filters, filterName.c_str(), &child) || !child)
			{
				VARIANT arg{};
				::VariantInit(&arg);
				arg.vt = VT_BSTR;
				arg.bstrVal = ::SysAllocString(filterName.c_str());
				ScopedVariant vAdded;
				const bool addOk = CallDispatchMethod(currentOwner, L"AddFilter", &vAdded.v, &arg, 1);
				::SysFreeString(arg.bstrVal);
				if (!addOk || !VariantToDispatch(vAdded.v, &child) || !child)
				{
					filters->Release();
					currentOwner->Release();
					outMessage = std::string(HR_U8("Visual Studio のフィルタ作成に失敗しました: ")) + WideToUtf8(filterName);
					return false;
				}
			}
			filters->Release();
			currentOwner->Release();
			currentOwner = child;
		}

		*outOwner = currentOwner;
		outMessage = HR_U8("Visual Studio の VCFilter ツリーを解決しました。");
		return true;
	}

	bool TryAddFileToVsFilterOwner(IDispatch* owner,
		const std::filesystem::path& filePath,
		IDispatch** outAddedItem,
		std::string& outMessage)
	{
		if (!owner || !outAddedItem) return false;
		*outAddedItem = nullptr;
		VARIANT arg{};
		::VariantInit(&arg);
		arg.vt = VT_BSTR;
		arg.bstrVal = ::SysAllocString(filePath.wstring().c_str());
		ScopedVariant vAdded;
		const bool ok = CallDispatchMethod(owner, L"AddFile", &vAdded.v, &arg, 1);
		::SysFreeString(arg.bstrVal);
		if (!ok)
		{
			outMessage = std::string(HR_U8("Visual Studio の VCFilter/VCProject への AddFile に失敗しました: ")) + WideToUtf8(filePath.wstring());
			return false;
		}
		if (VariantToDispatch(vAdded.v, outAddedItem) && *outAddedItem)
		{
			outMessage = std::string(HR_U8("Visual Studio の VCFilter/VCProject へ追加しました: ")) + WideToUtf8(filePath.wstring());
			return true;
		}
		outMessage = std::string(HR_U8("Visual Studio の VCFilter/VCProject へ追加しました(戻り値なし): ")) + WideToUtf8(filePath.wstring());
		return true;
	}

	bool TryResolveVsProjectItemsForFileDirectory(IDispatch* project,
		const std::filesystem::path& filePath,
		IDispatch** outItems,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		if (!project || !outItems) return false;
		*outItems = nullptr;

		fs::path projectPath;
		if (!TryGetProjectFullPath(project, projectPath) || projectPath.empty())
		{
			outMessage = HR_U8("Visual Studio プロジェクトのパスを取得できませんでした。");
			return false;
		}

		std::error_code ec;
		const fs::path projectDir = NormalizePathForCompare(projectPath.parent_path());
		const fs::path fileDir = NormalizePathForCompare(filePath.parent_path());
		if (projectDir.empty() || fileDir.empty())
		{
			outMessage = HR_U8("Visual Studio フィルタの解決対象パスが不正です。");
			return false;
		}

		fs::path relDir = fs::relative(fileDir, projectDir, ec);
		if (ec)
		{
			ec.clear();
			outMessage = HR_U8("プロジェクト相対のフォルダを解決できませんでした。");
			return false;
		}
		for (const auto& part : relDir)
		{
			const std::wstring s = part.native();
			if (s == L"..")
			{
				outMessage = HR_U8("プロジェクト外のファイルのため、Visual Studio ではルートに追加します。");
				return false;
			}
		}

		IDispatch* currentItems = nullptr;
		if (!TryGetProjectItemsDispatch(project, &currentItems) || !currentItems)
		{
			outMessage = HR_U8("Visual Studio プロジェクト項目へアクセスできませんでした。");
			return false;
		}

		if (relDir.empty() || relDir == L".")
		{
			*outItems = currentItems;
			return true;
		}

		for (const auto& part : relDir)
		{
			const std::wstring folderName = part.native();
			if (folderName.empty() || folderName == L".")
				continue;

			IDispatch* folderItem = nullptr;
			if (!TryFindChildProjectItemByName(currentItems, folderName.c_str(), &folderItem) || !folderItem)
			{
				VARIANT arg{};
				::VariantInit(&arg);
				arg.vt = VT_BSTR;
				arg.bstrVal = ::SysAllocString(folderName.c_str());
				ScopedVariant vAdded;
				const bool addFolderOk = CallDispatchMethod(currentItems, L"AddFolder", &vAdded.v, &arg, 1);
				::SysFreeString(arg.bstrVal);
				if (!addFolderOk || !VariantToDispatch(vAdded.v, &folderItem) || !folderItem)
				{
					currentItems->Release();
					outMessage = std::string(HR_U8("Visual Studio のフィルタ作成に失敗しました: ")) + WideToUtf8(folderName);
					return false;
				}
			}

			IDispatch* nextItems = nullptr;
			if (!TryGetProjectItemsDispatch(folderItem, &nextItems) || !nextItems)
			{
				folderItem->Release();
				currentItems->Release();
				outMessage = std::string(HR_U8("Visual Studio のフィルタ項目へ移動できませんでした: ")) + WideToUtf8(folderName);
				return false;
			}
			folderItem->Release();
			currentItems->Release();
			currentItems = nextItems;
		}

		*outItems = currentItems;
		return true;
	}
	}

	bool TryFindTopLevelProjectItemByFile(IDispatch* project, const std::filesystem::path& filePath, IDispatch** outItem)
	{
		if (!project || !outItem) return false;
		*outItem = nullptr;
		const auto normalizedTarget = NormalizePathForCompare(filePath);
		if (normalizedTarget.empty()) return false;

		IDispatch* items = nullptr;
		if (!TryGetProjectItemsDispatch(project, &items) || !items) return false;
		const bool found = TryFindProjectItemByFileRecursive(items, normalizedTarget, outItem);
		items->Release();
		return found;
	}
	namespace
	{

	bool TryFindVcFileByFullPathRecursive(IDispatch* owner, const std::filesystem::path& normalizedTarget, IDispatch** outFile)
	{
		if (!owner || !outFile) return false;
		*outFile = nullptr;

		ScopedVariant vFiles;
		IDispatch* files = nullptr;
		if (GetDispatchProperty(owner, L"Files", &vFiles.v) && VariantToDispatch(vFiles.v, &files) && files)
		{
			long count = 0;
			if (GetCollectionCount(files, count))
			{
				for (long i = 1; i <= count; ++i)
				{
					IDispatch* file = nullptr;
					if (!GetCollectionItem(files, i, &file) || !file) continue;
					std::wstring pathW;
					ScopedVariant vFullPath;
					ScopedVariant vRelativePath;
					if ((GetDispatchProperty(file, L"FullPath", &vFullPath.v) && VariantToWString(vFullPath.v, pathW)) ||
						(GetDispatchProperty(file, L"RelativePath", &vRelativePath.v) && VariantToWString(vRelativePath.v, pathW)))
					{
						const auto n = NormalizePathForCompare(pathW);
						if (!n.empty() && _wcsicmp(n.wstring().c_str(), normalizedTarget.wstring().c_str()) == 0)
						{
							*outFile = file;
							files->Release();
							return true;
						}
					}
					file->Release();
				}
			}
			files->Release();
		}

		ScopedVariant vFilters;
		IDispatch* filters = nullptr;
		if (GetDispatchProperty(owner, L"Filters", &vFilters.v) && VariantToDispatch(vFilters.v, &filters) && filters)
		{
			long count = 0;
			if (GetCollectionCount(filters, count))
			{
				for (long i = 1; i <= count; ++i)
				{
					IDispatch* child = nullptr;
					if (!GetCollectionItem(filters, i, &child) || !child) continue;
					if (TryFindVcFileByFullPathRecursive(child, normalizedTarget, outFile) && *outFile)
					{
						child->Release();
						filters->Release();
						return true;
					}
					child->Release();
				}
			}
			filters->Release();
		}
		return false;
	}


	bool IsBadEncodedVsFilterName(const std::wstring& name)
	{
		std::wstring lower = name;
		std::transform(lower.begin(), lower.end(), lower.begin(),
			[](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		return lower.find(L"%5c") != std::wstring::npos ||
			lower.find(L"%255c") != std::wstring::npos ||
			lower.find(L"%2f") != std::wstring::npos ||
			lower.find(L"%252f") != std::wstring::npos;
	}

	int TryRemoveBadEncodedVsFiltersRecursive(IDispatch* owner)
	{
		if (!owner) return 0;

		ScopedVariant vFilters;
		IDispatch* filters = nullptr;
		if (!GetDispatchProperty(owner, L"Filters", &vFilters.v) || !VariantToDispatch(vFilters.v, &filters) || !filters)
		{
			return 0;
		}

		int removed = 0;
		long count = 0;
		if (GetCollectionCount(filters, count))
		{
			for (long i = count; i >= 1; --i)
			{
				IDispatch* child = nullptr;
				if (!GetCollectionItem(filters, i, &child) || !child) continue;

				std::wstring name;
				ScopedVariant vName;
				const bool hasName = GetDispatchProperty(child, L"Name", &vName.v) && VariantToWString(vName.v, name);
				if (hasName && IsBadEncodedVsFilterName(name))
				{
					bool ok = CallDispatchMethod(child, L"Remove", nullptr, nullptr, 0);
					if (!ok) ok = CallDispatchMethod(child, L"Delete", nullptr, nullptr, 0);
					if (ok) ++removed;
				}
				else
				{
					removed += TryRemoveBadEncodedVsFiltersRecursive(child);
				}
				child->Release();
			}
		}

		filters->Release();
		return removed;
	}
	}

	bool TryRemoveFileFromRunningVisualStudioProject(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		std::string& outMessage)
	{
		HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const bool needUninit = SUCCEEDED(hrInit);
		if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE)
		{
			outMessage = HR_U8("COM 初期化に失敗しました。");
			return false;
		}

		IDispatch* dte = nullptr;
		if (!TryGetRunningVsDteForSolution(solutionPath, &dte, outMessage) || !dte)
		{
			if (needUninit) ::CoUninitialize();
			return false;
		}

		IDispatch* project = nullptr;
		if (!TryGetTopLevelProjectByName(dte, projectName, &project) || !project)
		{
			dte->Release();
			if (needUninit) ::CoUninitialize();
			outMessage = HR_U8("Visual Studio 上の ゲームプラグイン プロジェクトを見つけられませんでした。");
			return false;
		}

		const auto normalizedTarget = NormalizePathForCompare(filePath);
		bool ok = false;
		std::string method;

		// C++ プロジェクトでは EnvDTE.ProjectItems だけでは VCFilter 内のファイルを見つけられないことがある。
		// Project.Object(VCProject) の Files / Filters も直接たどって、VS上の項目も即時除去する。
		ScopedVariant vObject;
		IDispatch* vcProject = nullptr;
		if (GetDispatchProperty(project, L"Object", &vObject.v) && VariantToDispatch(vObject.v, &vcProject) && vcProject)
		{
			IDispatch* vcFile = nullptr;
			if (!normalizedTarget.empty() && TryFindVcFileByFullPathRecursive(vcProject, normalizedTarget, &vcFile) && vcFile)
			{
				ok = CallDispatchMethod(vcFile, L"Remove", nullptr, nullptr, 0);
				if (!ok) ok = CallDispatchMethod(vcFile, L"Delete", nullptr, nullptr, 0);
				vcFile->Release();
				method = "VCProject";
			}
			vcProject->Release();
		}

		if (!ok)
		{
			IDispatch* item = nullptr;
			if (TryFindTopLevelProjectItemByFile(project, filePath, &item) && item)
			{
				ok = CallDispatchMethod(item, L"Remove", nullptr, nullptr, 0);
				if (!ok) ok = CallDispatchMethod(item, L"Delete", nullptr, nullptr, 0);
				item->Release();
				method = "EnvDTE";
			}
		}

		VARIANT saveArg{};
		::VariantInit(&saveArg);
		saveArg.vt = VT_BSTR;
		saveArg.bstrVal = ::SysAllocString(L"");
		CallDispatchMethod(project, L"Save", nullptr, &saveArg, 1);
		::SysFreeString(saveArg.bstrVal);

		project->Release();
		dte->Release();
		if (needUninit) ::CoUninitialize();

		outMessage = ok
			? std::string(HR_U8("Visual Studio プロジェクト項目から除去しました。方式=")) + method
			: HR_U8("Visual Studio プロジェクト内に対象項目が見つかりませんでした。vcxproj/filters の再同期で除去します。");
		return ok;
	}
	namespace
	{


	const wchar_t* GetVsTextViewKindGuid()
	{
		// "指定されたテンプレートが見つかりません" in Visual Studio.
		return L"{7651A700-06E5-11D1-8EBD-00A0C90F26EA}";
	}

	bool TryActivateVsWindowVariant(const VARIANT& windowVariant)
	{
		IDispatch* windowDisp = nullptr;
		if (VariantToDispatch(windowVariant, &windowDisp) && windowDisp)
		{
			CallDispatchMethod(windowDisp, L"Activate", nullptr, nullptr, 0);
			windowDisp->Release();
			return true;
		}
		return false;
	}

	std::wstring QuoteVsCommandArgument(const std::wstring& value)
	{
		std::wstring out = L"\"";
		for (wchar_t c : value)
		{
			if (c == L'\"') out += L"\\\"";
			else out.push_back(c);
		}
		out += L"\"";
		return out;
	}

	std::filesystem::path FindDevenvExe()
	{
		namespace fs = std::filesystem;
		fs::path vswhere = FindVsWhereExe();
		if (!vswhere.empty())
		{
			std::string raw;
			std::wstring err;
			const std::wstring args = L"-latest -products * -requires Microsoft.VisualStudio.Component.CoreEditor -find Common7\\IDE\\devenv.exe";
			if (RunProcessCaptureStdoutToString(vswhere.wstring(), args, L"", raw, err))
			{
				size_t pos = raw.find_first_of("\r\n");
				std::string first = TrimCopy((pos == std::string::npos) ? raw : raw.substr(0, pos));
				if (!first.empty())
				{
					std::wstring w = Utf8ToWide(first.c_str());
					if (w.empty())
					{
						std::string u8;
						if (TryConvertBytesToUtf8(u8, first.data(), (int)first.size(), CP_ACP, 0))
							w = Utf8ToWide(u8.c_str());
					}
					fs::path p = w;
					std::error_code ec;
					if (fs::exists(p, ec))
					{
						return p;
					}
				}
			}
		}

		const wchar_t* candidates[] = {
			L"C:/Program Files/Microsoft Visual Studio/2022/Community/Common7/IDE/devenv.exe",
			L"C:/Program Files/Microsoft Visual Studio/2022/Professional/Common7/IDE/devenv.exe",
			L"C:/Program Files/Microsoft Visual Studio/2022/Enterprise/Common7/IDE/devenv.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Community/Common7/IDE/devenv.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Professional/Common7/IDE/devenv.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Enterprise/Common7/IDE/devenv.exe",
		};
		for (auto* c : candidates)
		{
			fs::path p = c;
			std::error_code ec;
			if (fs::exists(p, ec))
			{
				return p;
			}
		}
		return {};
	}

	bool TryOpenFileByDevenvEdit(const std::filesystem::path& filePath, std::string& outMessage)
	{
		const auto normalized = NormalizePathForCompare(filePath);
		if (normalized.empty())
		{
			outMessage = HR_U8("devenv /Edit: ファイルパスが不正です。");
			return false;
		}

		const auto devenv = FindDevenvExe();
		if (devenv.empty())
		{
			outMessage = HR_U8("devenv.exe が見つかりませんでした。");
			return false;
		}

		std::wstring cmdLine = QuoteVsCommandArgument(devenv.wstring()) + L" /Edit " + QuoteVsCommandArgument(normalized.wstring());
		std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
		cmdBuf.push_back(L'\0');

		STARTUPINFOW si{};
		si.cb = sizeof(si);
		PROCESS_INFORMATION pi{};
		BOOL ok = ::CreateProcessW(
			devenv.wstring().c_str(),
			cmdBuf.data(),
			nullptr,
			nullptr,
			FALSE,
			0,
			nullptr,
			nullptr,
			&si,
			&pi);

		if (!ok)
		{
			outMessage = HR_U8("devenv /Edit の起動に失敗しました。");
			return false;
		}

		::CloseHandle(pi.hThread);
		::CloseHandle(pi.hProcess);
		outMessage = std::string(HR_U8("devenv /Edit で開きました: ")) + WideToUtf8(normalized.wstring());
		return true;
	}

	bool TryOpenFileByDteDocumentsOpen(IDispatch* dte, const std::filesystem::path& filePath, std::string& outMessage)
	{
		if (!dte)
		{
			outMessage = HR_U8("Visual Studio DTE が無効です。");
			return false;
		}

		const auto normalized = NormalizePathForCompare(filePath);
		if (normalized.empty())
		{
			outMessage = HR_U8("Visual Studio で開くファイルパスが不正です。");
			return false;
		}

		ScopedVariant vMainWindow;
		IDispatch* mainWindow = nullptr;
		if (GetDispatchProperty(dte, L"MainWindow", &vMainWindow.v) && VariantToDispatch(vMainWindow.v, &mainWindow) && mainWindow)
		{
			CallDispatchMethod(mainWindow, L"Activate", nullptr, nullptr, 0);
			mainWindow->Release();
		}

		ScopedVariant vDocuments;
		IDispatch* documents = nullptr;
		if (!GetDispatchProperty(dte, L"Documents", &vDocuments.v) || !VariantToDispatch(vDocuments.v, &documents) || !documents)
		{
			outMessage = HR_U8("Visual Studio の Documents を取得できませんでした。");
			return false;
		}

		VARIANT args[4]{};
		for (auto& a : args) ::VariantInit(&a);
		args[0].vt = VT_BOOL;
		args[0].boolVal = VARIANT_TRUE;
		args[1].vt = VT_BOOL;
		args[1].boolVal = VARIANT_FALSE;
		args[2].vt = VT_BSTR;
		args[2].bstrVal = ::SysAllocString(GetVsTextViewKindGuid());
		args[3].vt = VT_BSTR;
		args[3].bstrVal = ::SysAllocString(normalized.wstring().c_str());

		ScopedVariant vDocument;
		bool ok = CallDispatchMethod(documents, L"Open", &vDocument.v, args, 4);
		::SysFreeString(args[2].bstrVal);
		::SysFreeString(args[3].bstrVal);

		if (!ok)
		{
			VARIANT arg{};
			::VariantInit(&arg);
			arg.vt = VT_BSTR;
			arg.bstrVal = ::SysAllocString(normalized.wstring().c_str());
			::VariantClear(&vDocument.v);
			ok = CallDispatchMethod(documents, L"Open", &vDocument.v, &arg, 1);
			::SysFreeString(arg.bstrVal);
		}
		documents->Release();

		if (!ok)
		{
			outMessage = std::string(HR_U8("Visual Studio の Documents.Open で開けませんでした: ")) + WideToUtf8(normalized.wstring());
			return false;
		}

		IDispatch* document = nullptr;
		if (VariantToDispatch(vDocument.v, &document) && document)
		{
			CallDispatchMethod(document, L"Activate", nullptr, nullptr, 0);
			document->Release();
		}

		outMessage = std::string(HR_U8("Visual Studio の既存ウィンドウで開きました: ")) + WideToUtf8(normalized.wstring());
		return true;
	}

	bool TryOpenFileByDteExecuteCommand(IDispatch* dte, const std::filesystem::path& filePath, std::string& outMessage)
	{
		if (!dte)
		{
			outMessage = HR_U8("Visual Studio DTE が無効です。");
			return false;
		}

		const auto normalized = NormalizePathForCompare(filePath);
		if (normalized.empty())
		{
			outMessage = HR_U8("Visual Studio で開くファイルパスが不正です。");
			return false;
		}

		ScopedVariant vMainWindow;
		IDispatch* mainWindow = nullptr;
		if (GetDispatchProperty(dte, L"MainWindow", &vMainWindow.v) && VariantToDispatch(vMainWindow.v, &mainWindow) && mainWindow)
		{
			CallDispatchMethod(mainWindow, L"Activate", nullptr, nullptr, 0);
			mainWindow->Release();
		}

		VARIANT args[2]{};
		::VariantInit(&args[0]);
		::VariantInit(&args[1]);
		args[0].vt = VT_BSTR;
		args[0].bstrVal = ::SysAllocString(QuoteVsCommandArgument(normalized.wstring()).c_str());
		args[1].vt = VT_BSTR;
		args[1].bstrVal = ::SysAllocString(L"File.OpenFile");

		const bool ok = CallDispatchMethod(dte, L"ExecuteCommand", nullptr, args, 2);
		::SysFreeString(args[0].bstrVal);
		::SysFreeString(args[1].bstrVal);

		if (!ok)
		{
			outMessage = std::string(HR_U8("Visual Studio の File.OpenFile コマンドで開けませんでした: ")) + WideToUtf8(normalized.wstring());
			return false;
		}

		outMessage = std::string(HR_U8("Visual Studio の既存ウィンドウで開きました: ")) + WideToUtf8(normalized.wstring());
		return true;
	}

	bool TryOpenFileByDteItemOperations(IDispatch* dte, const std::filesystem::path& filePath, std::string& outMessage)
	{
		if (!dte)
		{
			outMessage = HR_U8("Visual Studio DTE が無効です。");
			return false;
		}

		const auto normalized = NormalizePathForCompare(filePath);
		if (normalized.empty())
		{
			outMessage = HR_U8("Visual Studio で開くファイルパスが不正です。");
			return false;
		}

		ScopedVariant vItemOperations;
		IDispatch* itemOperations = nullptr;
		if (!GetDispatchProperty(dte, L"ItemOperations", &vItemOperations.v) ||
			!VariantToDispatch(vItemOperations.v, &itemOperations) || !itemOperations)
		{
			outMessage = HR_U8("Visual Studio の ItemOperations を取得できませんでした。");
			return false;
		}

		// 重要:
		// OpenFile(FileName, ViewKind) に ViewKind を渡すと、VS の状態や生成ファイルの種類によって
		// 「指定されたテンプレートが見つかりません」と誤判定されることがある。
		// そのため、まず FileName だけで「普通の物理ファイル」として開く。
		VARIANT arg{};
		::VariantInit(&arg);
		arg.vt = VT_BSTR;
		arg.bstrVal = ::SysAllocString(normalized.wstring().c_str());

		ScopedVariant vWindow;
		bool ok = CallDispatchMethod(itemOperations, L"OpenFile", &vWindow.v, &arg, 1);
		::SysFreeString(arg.bstrVal);

		if (!ok)
		{
			// 1引数で失敗した場合だけ TextView を指定する。
			// 空文字や CodeView はテンプレート解決に落ちることがあるので使わない。
			VARIANT args[2]{};
			::VariantInit(&args[0]);
			::VariantInit(&args[1]);
			args[0].vt = VT_BSTR;
			args[0].bstrVal = ::SysAllocString(GetVsTextViewKindGuid());
			args[1].vt = VT_BSTR;
			args[1].bstrVal = ::SysAllocString(normalized.wstring().c_str());

			::VariantClear(&vWindow.v);
			ok = CallDispatchMethod(itemOperations, L"OpenFile", &vWindow.v, args, 2);
			::SysFreeString(args[0].bstrVal);
			::SysFreeString(args[1].bstrVal);
		}

		itemOperations->Release();

		if (!ok)
		{
			outMessage = std::string(HR_U8("Visual Studio の既存ウィンドウでファイルを開けませんでした: ")) + WideToUtf8(normalized.wstring());
			return false;
		}

		TryActivateVsWindowVariant(vWindow.v);
		outMessage = std::string(HR_U8("Visual Studio の既存ウィンドウで開きました: ")) + WideToUtf8(normalized.wstring());
		return true;
	}

	bool TryOpenProjectItemInVs(IDispatch* projectItem, std::string& outMessage)
	{
		if (!projectItem) return false;

		VARIANT arg{};
		::VariantInit(&arg);
		arg.vt = VT_BSTR;
		arg.bstrVal = ::SysAllocString(GetVsTextViewKindGuid());

		ScopedVariant vWindow;
		const bool ok = CallDispatchMethod(projectItem, L"Open", &vWindow.v, &arg, 1);
		::SysFreeString(arg.bstrVal);

		if (!ok)
		{
			outMessage = HR_U8("Visual Studio でプロジェクト項目を開けませんでした。");
			return false;
		}

		TryActivateVsWindowVariant(vWindow.v);
		outMessage = HR_U8("Visual Studio のプロジェクト項目として開きました。");
		return true;
	}
	}

	bool TryOpenFileInRunningVisualStudio(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		std::string& outMessage)
	{
		HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const bool needUninit = SUCCEEDED(hrInit);
		if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE)
		{
			outMessage = HR_U8("COM 初期化に失敗しました。");
			return false;
		}

		IDispatch* dte = nullptr;
		if (!TryGetRunningVsDteForSolution(solutionPath, &dte, outMessage) || !dte)
		{
			if (needUninit) ::CoUninitialize();
			return false;
		}

		bool ok = false;
		IDispatch* project = nullptr;
		if (TryGetTopLevelProjectByName(dte, projectName, &project) && project)
		{
			IDispatch* item = nullptr;
			if (TryFindTopLevelProjectItemByFile(project, filePath, &item) && item)
			{
				ok = TryOpenProjectItemInVs(item, outMessage);
				item->Release();
			}
			project->Release();
		}

		if (!ok)
		{
			ok = TryOpenFileByDteDocumentsOpen(dte, filePath, outMessage);
		}
		if (!ok)
		{
			ok = TryOpenFileByDteItemOperations(dte, filePath, outMessage);
		}

		dte->Release();
		if (needUninit) ::CoUninitialize();
		return ok;
	}
	namespace
	{
		// IDispatch の参照を抜ける時に必ず Release する。
		struct DispatchRef
		{
			IDispatch* p = nullptr;
			DispatchRef() = default;
			DispatchRef(const DispatchRef&) = delete;
			DispatchRef& operator=(const DispatchRef&) = delete;
			~DispatchRef() { Reset(); }
			void Reset()
			{
				if (p) p->Release();
				p = nullptr;
			}
			IDispatch** Out()
			{
				Reset();
				return &p;
			}
			explicit operator bool() const { return p != nullptr; }
		};

		// この関数の間だけ COM を STA で初期化する (既に別モードで初期化済みならそのまま使う)。
		struct ScopedComApartment
		{
			bool ok = false;
			bool needUninit = false;
			ScopedComApartment()
			{
				const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
				needUninit = SUCCEEDED(hr);
				ok = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
			}
			~ScopedComApartment()
			{
				if (needUninit) ::CoUninitialize();
			}
		};

		void OpenFileInRunningVisualStudio(IDispatch* dte, const std::filesystem::path& filePath, std::string& outMessage)
		{
			if (!TryOpenFileByDteDocumentsOpen(dte, filePath, outMessage))
				TryOpenFileByDteItemOperations(dte, filePath, outMessage);
		}

		void AppendVsMessage(std::string& message, const std::string& part)
		{
			if (!part.empty()) message += std::string(HR_U8(" / ")) + part;
		}

		// 既に登録済みの項目。必要ならビルド除外を付け直し、開く。
		void HandleAlreadyRegisteredVsItem(IDispatch* dte, IDispatch* item, const std::filesystem::path& filePath,
			bool shouldExcludeFromBuild, bool openAfterAdd, const char* alreadyMessage, std::string& outMessage)
		{
			std::string excludeMsg;
			if (shouldExcludeFromBuild) TrySetVsFileExcludedFromBuild(item, excludeMsg);
			if (openAfterAdd) OpenFileInRunningVisualStudio(dte, filePath, outMessage);
			else outMessage = alreadyMessage;
			AppendVsMessage(outMessage, excludeMsg);
		}

		// 実フォルダに対応する VS Filter へ追加する。見つからなければ旧方式 (ProjectItems.AddFromFile) で追加する。
		// 項目一覧すら取れなければ false で outFatal を立てる。
		bool AddFileToVsProject(IDispatch* project, IDispatch* vcProject, const std::filesystem::path& filePath,
			DispatchRef& addedItem, std::string& addMessage, std::string& folderResolveMessage, bool& outFatal)
		{
			outFatal = false;
			DispatchRef filterOwner;
			if (TryResolveVsFilterOwnerForFileDirectory(vcProject ? vcProject : project, filePath, filterOwner.Out(), folderResolveMessage) && filterOwner)
			{
				if (TryAddFileToVsFilterOwner(filterOwner.p, filePath, addedItem.Out(), addMessage)) return true;
			}

			DispatchRef items;
			std::string legacyFolderResolveMessage;
			if (!TryResolveVsProjectItemsForFileDirectory(project, filePath, items.Out(), legacyFolderResolveMessage) || !items)
			{
				if (!TryGetProjectItemsDispatch(project, items.Out()) || !items)
				{
					outFatal = true;
					return false;
				}
			}

			VARIANT arg{};
			::VariantInit(&arg);
			arg.vt = VT_BSTR;
			arg.bstrVal = ::SysAllocString(filePath.wstring().c_str());
			ScopedVariant vAdded;
			const bool addOk = CallDispatchMethod(items.p, L"AddFromFile", &vAdded.v, &arg, 1);
			::SysFreeString(arg.bstrVal);
			if (!addOk) return false;
			VariantToDispatch(vAdded.v, addedItem.Out());
			addMessage = std::string(HR_U8("Visual Studio へのファイル追加(AddFromFile)を行いました: ")) + WideToUtf8(filePath.wstring());
			if (!legacyFolderResolveMessage.empty()) folderResolveMessage = legacyFolderResolveMessage;
			return true;
		}

		void SaveVsProject(IDispatch* project, IDispatch* vcProject)
		{
			VARIANT saveArg{};
			::VariantInit(&saveArg);
			saveArg.vt = VT_BSTR;
			saveArg.bstrVal = ::SysAllocString(L"");
			CallDispatchMethod(project, L"Save", nullptr, &saveArg, 1);
			::SysFreeString(saveArg.bstrVal);
			if (vcProject) CallDispatchMethod(vcProject, L"Save", nullptr, nullptr, 0);
		}
	}

	bool TryAddFileToRunningVisualStudioProject(const std::filesystem::path& solutionPath,
		const wchar_t* projectName,
		const std::filesystem::path& filePath,
		bool openAfterAdd,
		std::string& outMessage)
	{
		ScopedComApartment com;
		if (!com.ok)
		{
			outMessage = HR_U8("COM 初期化に失敗しました。");
			return false;
		}

		DispatchRef dte;
		if (!TryGetRunningVsDteForSolution(solutionPath, dte.Out(), outMessage) || !dte) return false;
		DispatchRef project;
		if (!TryGetTopLevelProjectByName(dte.p, projectName, project.Out()) || !project)
		{
			outMessage = HR_U8("Visual Studio 上の ゲームプラグイン プロジェクトを見つけられませんでした。");
			return false;
		}

		std::filesystem::path projectPath;
		const bool hasProjectPath = TryGetProjectFullPath(project.p, projectPath) && !projectPath.empty();
		const std::filesystem::path projectDir = hasProjectPath ? NormalizePathForCompare(projectPath.parent_path()) : std::filesystem::path();
		const bool shouldExcludeFromBuild = !projectDir.empty() && ShouldExcludeCppFromDirectPluginBuild(projectDir, filePath);

		ScopedVariant vObject;
		DispatchRef vcProject;
		if (GetDispatchProperty(project.p, L"Object", &vObject.v)) VariantToDispatch(vObject.v, vcProject.Out());
		if (vcProject) TryRemoveBadEncodedVsFiltersRecursive(vcProject.p);

		DispatchRef existingVcFile;
		if (vcProject && TryFindVcFileByFullPathRecursive(vcProject.p, NormalizePathForCompare(filePath), existingVcFile.Out()) && existingVcFile)
		{
			HandleAlreadyRegisteredVsItem(dte.p, existingVcFile.p, filePath, shouldExcludeFromBuild, openAfterAdd,
				HR_U8("Visual Studio VCProject には既に登録済みです。"), outMessage);
			return true;
		}
		DispatchRef existingItem;
		if (TryFindTopLevelProjectItemByFile(project.p, filePath, existingItem.Out()) && existingItem)
		{
			HandleAlreadyRegisteredVsItem(dte.p, existingItem.p, filePath, shouldExcludeFromBuild, openAfterAdd,
				HR_U8("Visual Studio プロジェクトには既に登録済みです。"), outMessage);
			return true;
		}

		DispatchRef addedItem;
		std::string folderResolveMessage;
		std::string addMessage;
		bool fatal = false;
		if (!AddFileToVsProject(project.p, vcProject.p, filePath, addedItem, addMessage, folderResolveMessage, fatal))
		{
			if (fatal)
			{
				outMessage = HR_U8("Visual Studio プロジェクト項目が取得できませんでした。");
				return false;
			}
			outMessage = std::string(HR_U8("Visual Studio へのファイル追加に失敗しました: ")) + WideToUtf8(filePath.wstring());
			AppendVsMessage(outMessage, addMessage);
			return false;
		}
		if (!addedItem) TryFindTopLevelProjectItemByFile(project.p, filePath, addedItem.Out());

		std::string excludeMsg;
		if (shouldExcludeFromBuild && addedItem) TrySetVsFileExcludedFromBuild(addedItem.p, excludeMsg);
		if (openAfterAdd) OpenFileInRunningVisualStudio(dte.p, filePath, outMessage);
		SaveVsProject(project.p, vcProject.p);

		if (outMessage.empty())
		{
			outMessage = addMessage.empty()
				? (std::string(HR_U8("Visual Studio プロジェクトへ追加しました: ")) + WideToUtf8(filePath.wstring()))
				: addMessage;
		}
		AppendVsMessage(outMessage, folderResolveMessage);
		AppendVsMessage(outMessage, excludeMsg);
		return true;
	}
}
