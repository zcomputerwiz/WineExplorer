<!--
SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer contributors
-->
# The Windows Calculator on Wine (lab only)

The installed Microsoft Store Calculator (11.2607.0.0, x64) is the first real UWP target. The owner allowed copying the
package into the owned lab VM for tests (2026-11-14); none of its files enter this or any other repository, CI or
release. Only observations are recorded here.

## How it runs (lab)

`calc-run.sh` (lab helper, kept with the lab scripts): a fresh prefix; the `uwp-xaml` component (XamlShim release zip,
default 0.3.3) and the `uwp-frameworks` component through their own install code; the package zipped and installed with
`wexappx install --development` (its five framework dependencies resolve in the machine catalog); activation through the
U1.0 launcher with `XAMLSHIM_TRACE=1`; screenshots of the Xvfb screen. `CAND=<candidate>` picks the lab build (default
`u11-2`, the November one). The zip leaves out `microsoft.system.package.metadata\`: Windows adds that folder when it
installs a package, so it is not in the package's block map, and wexappx (block-map check, B68) refuses a package that
carries it.

## Status, 2026-11-14

Works, unmodified package: install and dependency resolution; the .NET Native runtime (`mrt100_app.dll`,
`SharedLibrary.dll`) initialises without `mrt100.dll`; `CoreApplication.Run` with our view source; XamlShim serves
`Windows.UI.Xaml.Application`, composes the app's `Calculator.App` (outer object, initialization callback).

Stops at: the initialization callback. The app's own `CalcViewModel.dll` (activated in-package) fails in `DllMain`:
its C++/CX static initialisers register dependency properties, which needs `Windows.UI.Xaml.PropertyMetadata`; the
factory is missing, a `Platform::Exception` (C++ exception `e06d7363`) ends the initialisation. `OnLaunched` then
returns `E_NOINTERFACE`. Nothing is drawn yet. Also seen, not fatal so far: `Windows.System.MemoryManager` (Wine).

## Size of what is left (lower bound)

(The count that stood here came from strings of the package's binaries and was removed; the open-source scan in `GAPS.md` is the basis.)
XamlShim 0.2.0 serves about 30 of the `Windows.UI.Xaml` types. The Calculator's (open-source) code uses, among others: `DependencyObject`/`DependencyProperty`/
`PropertyMetadata`/`PropertyPath`, `Style`/`Setter`/`ResourceDictionary`, `Binding`/`XamlBindingHelper`/
`XamlMarkupHelper`, `VisualStateManager`/`StateTriggerBase`, `Flyout`/`FlyoutBase`/`Popup`/`ContentDialog`/`ToolTip`,
`AutoSuggestBox`, `RichEditBox`/`RichTextBlock`, `Slider`, `ToggleSwitch`, `RadioButton`, `Viewbox`, `Canvas`,
`UserControl`, `ContentPresenter`, `KeyboardAccelerator`, `FocusManager`, `VisualTreeHelper`, `ThemeShadow`,
`ElementCompositionPreview`. WinUI 2 itself is native code over the system XAML and Composition, the hardest part.

### Later the same day (uno-uwp 475245e3, lab build of XamlShim)

Dependency properties from native code work (the probe's checks match Windows): `CalcViewModel.dll` loads and registers
its properties (`LocalizationService.FontType`/`FontSize` attached, `NarratorNotifier.Announcement`), the application's
initialisation completes (`Application.HighContrastAdjustment`, which Uno lacks, is stored on the shim). `OnLaunched`
then fails in the application's own code: "Unable to cast object of type
`Windows.ApplicationModel.Activation.LaunchActivatedEventArgs`". The open-source Calculator (`microsoft/calculator`, MIT)
reads `args.User.NonRoamableId` (`IActivatedEventArgsWithUser`, `Windows.System.User`), `args.PrelaunchActivated`
(`IPrelaunchActivatedEventArgs`), `Arguments`, `Kind`, `SplashScreen`, then `ApplicationView` and the jump list. Wine's
launch arguments (`twinapi.appcore`) implement `IActivatedEventArgs` and `ILaunchActivatedEventArgs` only, and Wine has
no `Windows.System.User`. Next: measure those interfaces on Windows with the probe, then implement them in Wine.

### 2026-11-15 (Wine e863e73a, uno-uwp SizeHelper)

The launch arguments now have the interfaces Windows gives them (with the user, prelaunch, view, view switcher,
tile info), `Windows.System.User` exists, `ApplicationView.GetForCurrentView` gives a real view (`SetPreferredMinSize`,
`TryResizeView`, the launch preferences), `SizeHelper` is served; the probe's 21 launch lines are the same on Wine as on
Windows 11. The Calculator passes those calls and stops at `Application.Resources` (null): its `App.xaml` resources
(WinUI 2's `XamlControlsResources`, theme dictionaries, its own converters and controls) were never loaded. Its
`App()` calls `InitializeComponent()`, but no `LoadComponent` reaches XamlShim; how the compiled `App.xaml` reaches the
XAML layer is the next thing to find. Loading it needs the application's own (native) types inside Uno's XAML reader.
Also asked for and missing: `Windows.System.User` statics, `Windows.Foundation.Diagnostics.AsyncCausalityTracer`,
`Windows.System.MemoryManager`.

### 2026-11-15 (Wine development 1fab56f6, uno-uwp a36195de35)

As on Windows (probe: Resources fail with E_UNEXPECTED in `App()`, hold `App.xaml`'s resources at `OnLaunched`), the
framework itself loads `App.xbf` from `resources.pri` into `Application.Resources` between construction and
`OnLaunched`; XamlShim now does so. Of the Calculator's: the merged `XamlControlsResources` and 55 plain entries load;
its three theme dictionaries ("Implicit content is not supported on ApplicationTheme") and button styles fail in Uno's
XAML reader. Reading `Resources["AppMinWindowWidth"]` failed on Wine's `PropertyValue.GetRuntimeClassName` stub (Wine
22af9251 fixes it); `Windows.Globalization.Fonts.LanguageFontGroup` was missing (Wine f50b362a adds it);
`Window.Dispatcher` was null (XamlShim a36195de35). The Calculator now navigates to `MainPage` and loads its XBF;
Uno's XAML reader stops at the application's own control `{using:CalculatorApp}TitleBar`. Next: native application
types (their `IXamlMetadataProvider`) inside Uno's XAML reader, then the theme dictionaries.

### 2026-11-15, later (Wine development aaa610f4, uno-uwp 42a7a44426)

The application's own controls and markup extensions now work inside Uno's XAML reader (stand-in .NET types the
application's controls compose over; members forwarded to its `IXamlMember`). `TitleBar` is constructed, loads its
XAML and connects its elements, after Wine gained the view title bars (f140b080) and `Windows.UI.Colors` (aaa610f4)
and XamlShim `Window.SetTitleBar`. `ResourceString` extensions get their names. Open:
- WinUI 2: `MainPage` fails at `Connect 16 NavView` (E_NOINTERFACE): the application expects WinUI 2's native
  `Microsoft.UI.Xaml.Controls.NavigationView` (from the `Microsoft.UI.Xaml.2.8` framework); XamlShim gives Uno's.
- Community Toolkit `SettingsExpander`: its content property (`Items`, a collection) and members whose values are
  framework objects (`HeaderIcon` = `FontIcon`) are not forwarded yet; default styles from the toolkit's
  `Themes/Generic.xaml` are not applied.
- `App.xaml` theme dictionaries and styles that Uno's reader rejects.

### 2026-11-15, evening (Wine development 0a4975cf, uno-uwp 87e605b2dd)

WinUI 2 is mapped onto Uno: XamlShim's WinUI 2 interfaces are generated from metadata built from WinUI 2's
MIT-licensed IDL (`wex/winui2/build-metadata.ps1`, no Microsoft binary), and a Uno control that WinUI 2 also has
(`NavigationView`) gets the WinUI 2 shim. `NavView` and `Popup` connect; Wine gained
`ApplicationView.GetApplicationViewIdForWindow` (2337013f) and `UserActivityRequestManager` (0a4975cf), both
measured on Windows with the XAML probe. `MainPage` is now constructed, the Frame navigates to it and becomes
`Window.Content`. Then:
- `OnLaunched` ends with KeyNotFoundException ("key") thrown in the application's code (not a failed
  `Application.Resources` lookup).
- `Loaded` handlers fail: after `Popup.IsOpen` (E_NOTIMPL) and after `NavigationView.MenuItemsSource` (null).
- Nothing is drawn yet (blank screenshot).
- `App.xaml`: the three theme dictionaries ("Implicit content is not supported" in Uno's reader), the button styles
  (`CalcButtonStyle`, `NumericButtonStyle*`, `OperatorButtonStyle`, ...) and one merged dictionary do not load.
- `Settings`: the toolkit `SettingsExpander`'s content (`Items`) and icon members are not forwarded.

Later (uno-uwp d5ae3be9a2): `App.xaml` now loads as a whole (92 entries, 3 theme dictionaries, 2 merged). XamlShim
resolves conditional namespaces, takes `<StaticResource>` aliases and enum values out and adds them after loading,
qualifies application types in `TargetType`, gives attached setter properties back their owner (XbfKit drops it),
leaves out setters of properties Uno lacks (`RichEditBox.ContentLinkForegroundColor`), and finds the application's
own dependency properties for style setters (`IXamlType.RunInitializer` first). Still open: the KeyNotFoundException
at the end of `OnLaunched`, the two failing `Loaded` handlers, `Settings`, and nothing drawn yet.

### 2026-11-15, night (Wine development f1347be7, uno-uwp 90eb538e82)

`OnLaunched` completes and the window is shown (320x500, the minimum size the application sets; the CoreWindow
frame holds Uno's window). The KeyNotFoundException was Wine's settings `Lookup` of a missing key (E_BOUNDS where
Windows gives null; Wine a2356079). XamlShim now connects a page's root and its x:Bind binding connector
(`IComponentConnector2`), loads a page's own `<Page.Resources>`, forwards the application's converters and commands,
and serves statics' property getters (`Popup.IsOpenProperty`). The visual tree has the main page, the TitleBar and
Uno's NavigationView template. Next: `NavigationView.MenuItemsSource` is the application's own observable vector of
categories, which needs a .NET list over the native `IVector` (with `VectorChanged`) and item templates whose x:Bind
bindings reach native items; the content area (the Standard calculator) is navigated to from there. Then `Settings`
(toolkit `SettingsExpander` content and icons).

Later (Wine development 19df3184, uno-uwp 50bbf05770): the application's collections are .NET lists for Uno
(`IBindableVector`/`IVector<Object>`, VectorChanged relayed), root element attributes are applied (`TitleBar`
`Height="32"`), and Wine has `Language.IsWellFormed`/`CurrentInputMethodLanguageTag` (19df3184). The main page's
bindings complete and the Calculator creates its first view, which stops at
`Windows.Globalization.NumberFormatting.DecimalFormatter` (not in Wine; no prior art upstream) and
`Windows.UI.Xaml.Controls.DataTemplateSelector` (not yet served by XamlShim). Also seen: the application asks 74 times
for WinUI 2's `Microsoft.UI.Xaml.XamlTypeInfo.XamlControlsXamlMetaDataProvider`; one Loaded handler still throws
NotImplementedException.

### 2026-11-16 (Wine development 0845ed03, uno-uwp 19d5ccc234 and later)

The view model is made: Wine has `IApplicationView4` (the application asks `IsViewModeSupported(CompactOverlay)`
when it sets its mode, before it makes the view model), and XamlShim serves `PropertyChangedEventArgs` (the C++/CX
view model makes one for every property it changes). With `SizeChangedEventArgs`, `Style` and twelve more classes
generated (the shim now logs each framework class served by its base class's shim), `OnLaunched`, `OnNavigatedTo`
and every event handler return S_OK.

It draws. The X screenshot of the screen is black inside the window frame (the screen does not show Uno's window
surface), but the window's pixels read back through GDI (`XamlShim` writes `xamlshim-window.bmp` 5 s after the
window is placed, with `XAMLSHIM_TRACE=1`; the quick loop fetches it as `calc-window.png`) show the title "Calculator",
the navigation button, "Standard", the keep-on-top and history buttons and the accent-coloured "=" button.

Later (uno-uwp 22fab8e31b): the Standard calculator is drawn with its display ("0") and the whole keypad: digits,
operators and the icon glyphs of the package's own font. What it took in XamlShim: `Style.BasedOn` completed from
the XAML (Uno's reader left 31 of the application's 42 unresolved, so the buttons kept no setters of
`CalcButtonStyle` and were 0 pixels high); `ms-appx:///` values of the application mapped to its package's files
(Uno looks in its own folder); every scalar `PropertyValue` (the digit buttons' content is a Char16);
`ContentControl.Content` taking values; the application's `OnApplyTemplate` overrides called (the display control
finds its text block there); bindings by `ElementName` to the compiled XAML's root followed from the root's property.
(Both were fixed later, see "Layout fixed".)

Later the same day (Wine development f0f972f8, uno-uwp see its log): **7 + 5 = 12 by mouse**. The clicks (a Wine program,
`lab-helpers/calc-input.c`, SendInput on the lab's display) reach Uno and its buttons; the display shows 7, 7, 5, 12.
What it took: Uno's window was never a child of the CoreWindow (`SetParent` failed with 5023: Wine's server needs the
same DPI awareness and the CoreWindow's thread was system aware, where Windows' is per-monitor, measured with the
XamlProbe; Wine 41c7bf93), so pointer positions were the screen's; the child window is held to the CoreWindow's client
area; bindings (`{Binding Path}`) to the application's native objects (the view model) now read through the application's
XAML metadata (`DynamicObject`, `INotifyPropertyChanged` forwarded), so each button's `ButtonPressed` command is
bound; and the IInspectable pointer of a shim object is usable as its default interface (.NET Native called a class's
member through the pointer it had met as `Object`: a null vtable slot). Wine f0f972f8: `GetIids` of the dispatcher.
**7 + 5 Enter by keyboard gives 12 as well** (uno-uwp, no Wine change: Wine's CoreWindow already raises KeyDown, KeyUp and
CharacterReceived from its window messages, but the keys go to Uno's window, the focused one). XamlShim sends the key
messages of Uno's window to the CoreWindow first and keeps a key the application marked handled from Uno's tree;
Uno takes the character TranslateMessage posted from the queue itself, so it is sent along with its key; the stand-ins of
application types get static `Get`/`Set` methods for the members their XAML metadata says are attachable (Uno's reader
ignored `KeyboardShortcutManager.Character` and `.VirtualKey` without them: no key was registered); an `IReference<T>` of an
application type (`ResourceVirtualKey` gives a `MyVirtualKey`) is kept as the application's object.
**Layout fixed** (uno-uwp fcd89337db): the decimal point and the clipped keypad text were one bug. The first full layout threw
in NavigationView ("Null encountered as data template": the application's `NavViewMenuItemTemplateSelector` had no templates,
because Uno's reader left its `{StaticResource}` attributes null, as it does `Style.BasedOn`, and its `SelectTemplateCore
was never called), so every element kept the measure of its first pass: text boxes 10 px high, glyphs cut at the bottom.
The fix: the selectors' `SelectTemplateCore` is forwarded to the application; their template references are filled once the
dictionary is built; one .NET wrapper per application object (Uno compares by reference, and NavigationView's SelectedItem
looped to a stack overflow with a new wrapper on every read); `DataTemplate` is a shim class. `XAMLSHIM_LATE_TREE=<s>` dumps the
tree again later (with `INPUT`); the dump shows metrics, available size and `STALE` for elements arranged larger than measured.
**Expression line works** (uno-uwp, see its log): "7 +" and "7 + 5 =" show above the display. The null reference was an
unregistered class: the application's generated x:Bind code for a DataTemplate activates `Windows.UI.Xaml.Markup.XamlBindingHelper`,
which failed with 0x80040154 inside `GetBindingConnector`, so the bindings object never reached the element (its text block
stayed null). Found by logging each template's GetBindingConnector result, not by the crash address. XamlBindingHelper is a
shim class now; the ids of a template's children are connected to the bindings of the template instance being built; and an
`ItemsStackPanel` in the panel of a plain `ItemsControl` is a `StackPanel` (Uno's stays zero wide there).
Seen and left: each template element first gets the inherited DataContext (the view model) and the application's handler
fails the cast (E_NOINTERFACE, logged as an event handler error); the item follows and the bindings update.

Earlier next step: dependency-property registration from native code (`DependencyProperty.Register*` with `TypeName` owner and
property types that are not .NET types, `PropertyMetadata` with a native `PropertyChangedCallback`), then the next gap
the Calculator shows. Prior art and the Wine gaps others listed for the Calculator: `tests/uwp/frameworks/README.md`.

### 2026-11-16, fresh verification (lab build 0.2.129 of XamlShim = uno-uwp d41002cd07, Wine 88541ec9)

`calc-run.sh` with a fresh prefix: install and launch unchanged, no `NtRaiseException`, no `STALE` layout in the tree
dump; the window readback shows the whole Standard calculator (title bar, menu, "0" display, 24 keys with the "."
visible and no clipped text). Still logged: 107 `XamlControlsXamlMetaDataProvider` activation failures (WinUI 2's
provider, not registered) and the `mrt100.dll` delay-load note. Settings and the remaining Wine classes of the gap list
are next.

### 2026-11-16, Settings (uno-uwp d9d4af4185)

The Settings page opens (navigation menu, Settings) and shows the Appearance and About groups with their expander cards
(icon, "App theme" / "Calculator" header, description, chevron), the feedback link and the contribution text.
Needed: the default styles of the package's control libraries (`Themes\Generic.xbf` of the toolkit's settings controls
and of the graph control, with their `Source` dictionaries put in place, merged into the application's resources), the
toolkit's `CornerRadiusConverter` and `SettingsExpanderItemStyleSelector` (not in the application's metadata, written
here from how the styles use them), a `TemplateBinding` as content or as a whole property element turned into the
attribute form Uno reads, a style's `Resources` setter hoisted into a merged dictionary, and `GridLength` from the
ABI by its constructor. Not yet (fixed on 2026-11-17, below): a click on the "App theme" card did not expand it, and `XamlControlsXamlMetaDataProvider` (WinUI 2) stays unregistered
(Wine does not serve classes of a package's dependencies; the process package's class table holds only the
package's own). The lab's input steps now wait longer (`INPUT=settings`, `INPUT_MORE=1`): the guest is often busy.

### 2026-11-17, fresh run and the Settings expanders (uno-uwp 6711e75b5d)

The fresh run (Wine bb08d101 with the new classes, XamlShim 0.2.129) installs, launches and shows the Standard view; 7 + 5 =
gives 12 by clicks. The only error lines are the launcher's `ApplicationActivationManager` CLSID (not registered in a lab
prefix) and the `mrt100.dll` delay load. The Settings cards now expand and collapse on a click: "App theme" shows
Light, Dark and Use system setting, "Calculator" shows the licence links. Three causes, found with the trace-only
`XAMLSHIM_HITTEST` diagnostics (pointer events inside the popup, the expander's toggle button, the repeater's source):
(1) the stand-ins of the application's controls overrode only `OnApplyTemplate`, so Uno's `ButtonBase` took the press at
the toolkit's `SettingsCard` although the card, not clickable, does not handle it in WinUI; the input and focus overrides
of `IControlOverrides` now go to the application first, and its call to the base is Uno's. (2) An item written in a
collection's property element (`SettingsExpander.Items`) was set as the property, which the collection refuses; it is
added (`IXamlType.AddToVector`). (3) The expander's `ItemsRepeater` is WinUI 2's class, served as a bare element, so the
toolkit's cast failed and the repeater never got its items; WinUI 2's `ItemsRepeater` (and its element event arguments)
is generated now. Not yet checked: choosing a theme (the radio buttons).

### 2026-11-17, the modes (uno-uwp 7daa76b182, Wine fcf9871d)

`INPUT=modes` (lab `calc-input.exe`) opens each mode of the navigation pane, `XAMLSHIM_CHECKS=14 TILE=5` reads the window
back after each step. Scientific, Programmer, Date calculation, Currency and Volume now open and show their layout
(Scientific and Programmer overwrote the Standard keys before). Fixed: `XamlMarkupHelper.UnloadObject` (the
Calculator unloads the layout it leaves; XamlReader builds every element at once, so the element is collapsed and
`FindName` shows it again), `SelectionChangedEventArgs`, WinUI 2's `ItemsRepeater`, the `ComboBox`/`CalendarDatePicker`
classes with their dates (`DateTime` is ticks since 1601 on the ABI, `DateTimeOffset` in Uno), named objects of the
application's own types (converters) connected as their native objects, and in Wine `Windows.Web.Http.HttpClient`
(the object only; the Calculator makes one and never calls it). Not yet: the Date calculation page shows both of its
sub-layouts at once, the Currency page shows the volume units (no currency data), the dark theme leaves the page and card
backgrounds light (text turns white), and the toolkit expander's item container style is not applied (its style
selector is a stand-in the application cannot call).

### 2026-11-17, XamlShim 0.3.0

Released from uno-uwp 7daa76b182 (tag `wex-xamlshim-v0.3.0`, CI green): `xamlshim-0.3.0-win-x64.zip`, 59804097 bytes,
SHA-256 2bdb9d8d4278..., 114 classes. The `uwp-xaml` component pins it (terms identity updated). A fresh lab run with that
zip (component install by `e2e-component.py`, verify full) launches the Calculator to its Standard view; the 99 component
tests pass.

### 2026-11-17, XamlShim 0.3.1 and what stays open

0.3.1 (uno-uwp ecedd91ab5 and the StyleSelector commit; `xamlshim-0.3.1-win-x64.zip`, 59807876 bytes): the window's own
background follows the content's theme (Uno updates its root visual for the application's theme only; the Calculator
sets `RequestedTheme` on its root element), and the toolkit expander's `StyleSelector` is served, so its item container
style is applied. Wine b3370991 adds `PowerManager`. Open, with what is known:
* Dark theme: toolkit card and expander item backgrounds keep their light values. The toolkit's `Generic.xbf` is
  loaded entry by entry (as a whole it fails to parse), and the `{ThemeResource}` references inside its Default/Light
  theme dictionaries are resolved when each entry is loaded, with the light theme; they must be resolved at lookup
  time in the theme of the element.
* Date calculation: both sub-layouts show. `AddSubtractDateGrid` is `x:DeferLoadStrategy="Lazy"` with
  `Visibility="{x:Bind ViewModel.IsDateDiffMode, Converter=...}"`. XamlReader builds it at once, so its binding is
  initialised before the view model is set; the application's `FindName("AddSubtractDateGrid")` should be the point where
  the binding is initialised.
* Currency: the page shows the volume units; the handler ends with E_NOTIMPL while a worker thread loads data, which
  needs a managed stack to place.

### 2026-11-17, Date calculation: what the trace shows (not fixed)

`XAMLSHIM_WATCH` and the call trace now show: the page's `Loading` and `Loaded` are raised (`dateCalculator.Loading` at
the right time, after its `DataContext` is set), the application's handler for the lazy `AddSubtractDateGrid` runs
(`FindName`, `MinDate`/`MaxDate`, `PlaceholderText`), and the application then sets no `Visibility` at all: neither
`DateDiffGrid` nor `AddSubtractDateGrid` gets a `put_Visibility`, so the compiled `x:Bind` of
`ViewModel.IsDateDiffMode` through `BooleanToVisibility(Negation)Converter` is not evaluated, or evaluates to no change.
Uno's own converter path is not used (the converters are looked up by the application: `ResourceDictionary.Lookup`).
The application also throws "Unrecognized custom TypeName" (E_INVALIDARG) many times while the page loads: a
`GetXamlType(TypeName)` probe of the shim's. Next: find which `TypeName` it is (the kind and name are in
`NativeObjects.ToTypeName`) and whether that probe is the one the bindings need.

### 2026-11-18, Date calculation fixed (uno-uwp 9178f2efee)

Root cause: not the app's x:Bind. XbfKit writes a `{Binding Path, Converter={StaticResource K}}` as
`<Grid.Visibility><Binding Converter=... Path=.../></Grid.Visibility>`; Uno's reader resolves the StaticResource while the
element is outside the tree and leaves `Converter` null, so the bool was used raw and both sub-layouts showed (no
`put_Visibility` was expected: Uno's own binding sets the property). `XbfLoader.BindingAttributes` now writes such
bindings as `ConverterBinding.Bindings`, whose `LazyConverter` looks the key up in the element's parents' resources and the
application's when evaluated. A C++/CX converter returns a boxed `IReference<Visibility>`; `NativeObjects.Convert` unboxes
framework enums through that interface (it also fixes the Calculator page's own negation converters). Quick run: only
the difference layout shows, `AddSubtractDateGrid` Collapsed; all modes still open. Still open: Currency (E_NOTIMPL on a
worker thread), dark theme cards.

### 2026-11-18, Currency: E_NOTIMPL placed

The currency page's SelectionChanged handler ended in E_NOTIMPL because it calls `ConnectionProfile::GetConnectionCost` (a stock Wine stub; the
log line `connection_profile_GetConnectionCost ... stub!` sits right before the `RoOriginateLanguageException 0x80004001`). Wine branch
`claude/uwp-connectioncost` (1fdd6ee0) implements it. Result: the page no longer shows the volume units; with no network the
pickers are empty. Dark cards: the toolkit `Generic.xbf` whole-file parse still fails (`x:Object` unknown in `TryProcessStyle`);
stripping the `BasedOn` of the styles does not help (it fails the same way), so the cause is another construct in that file.

### 2026-11-18, XamlShim 0.3.2 (uno-uwp 7aa5935c84)

Date calculation (converter bindings), dark toolkit cards and expander items, and the toolkit Generic.xbf as a whole: its merged
dictionaries declare their own prefixes while Uno resolves a Style TargetType against the root's (hoisted now), and its theme
aliases (`SettingsCardBackground` = `CardBackgroundFillColorDefaultBrush`) are looked up with Uno's ambient requested theme set to
the dictionary's own, so Default (dark) and Light get their own values. `xamlshim-0.3.2-win-x64.zip`, 59811791 bytes, SHA-256
7047f79a093a...; the `uwp-xaml` component pins it (17 component tests pass). Still open: in the dark theme the Settings page
headings ("Settings", "Appearance", "About") are dim; `calc-input.c` clicks "Dark" at the real card layout now.

### 2026-11-21, dim headings in the dark theme: fixed in XamlShim 0.3.3

The headings come from styles whose text brush was resolved in the light theme, and re-applying the style (also under Uno's
dark theme scope) gives the same brush again. XamlShim now walks the tree and the open popups (the Settings page is in a
popup) after a theme change and swaps a `TextFillColor*` brush for the same key of the element's own theme. The quick run
shows white headings; the clicks flow still gives 7 + 5 = 12. A page built while the theme is already Dark was not tried.

Earlier notes, cause narrowed:

Switching to Dark at run time leaves `TextBlock`s whose foreground comes from a style (`CategoryNameTextBlockStyle`, `BodyStrongTextBlockStyle`:
based on WinUI's `SubtitleTextBlockStyle`/`BodyTextBlockStyle`, with `BasedOn` set by XamlShim after the load) at the light value
(`#E4000000`), while controls with their own default style turn white. The popup content is in the Dark theme (`ActualTheme`); the
base style's `{ThemeResource}` foreground is not re-resolved on the change. Cosmetic; a page built while the theme is already Dark
was not tried (the lab prefix is rebuilt for every run). Keys, clicks, modes, date and settings flows pass on 0.3.2.

XamlShim 0.3.3 (`wex-xamlshim-v0.3.3`, 59813000 bytes, SHA-256 972a8c415eec...) is released and pinned (`uwp-xaml`; the terms differ from 0.3.2
only by the version line, 17 component tests pass). Fresh run (`calc-run.sh`, release zip): component and frameworks install, the package
installs through wexappx, OnLaunched is reached, no shim exceptions. `calc-run.sh` now sets the run directory to 0755: the component's
staging area refuses a parent that others can write to.

### 2026-12-05, fresh run on the current build (Wine 1171 tree 02a65bd0 + B230, XamlShim 0.3.3)

`CAND=s1171c calc-run.sh`: the `uwp-xaml` component unpacks 298 files and registers 115 classes, the five framework packages
install, the Calculator installs through wexappx and starts: `Frame.Navigate` to `CalculatorApp.MainPage`, the display reads
0, no shim exceptions. The screenshot shows Standard mode with every key drawn. Two differences from Windows: the window
frame's title is `CalculatorApp.exe` (Windows: "Calculator"), and the two icon glyphs beside "Standard" (keep on top, history)
draw wrong. Remaining error lines: the class `{45ba127d-10a8-46ea-8ab7-56ea9078943c}` not registered, and the expected
delay-load failure of `mrt100.dll` (.NET Native without it, as on Windows).

Two lab-helper fixes found on the way (no product change): the package copy carried `microsoft.system.package.metadata\`,
which wexappx's block-map check now refuses (the zip step leaves it out), and `calc-prep.sh` made its base directory
writable by the group, which the component's staging check refuses (0755 now, as `calc-run.sh` already did).

Input on the same build (`CAND=s1171c`, base prefix from `calc-prep.sh` in 29 s, then `calc-quick.sh` with `INPUT=clicks`
and `INPUT=keys`): both flows type 7 + 5 =, and the shim's display readbacks go 0, 7, 7, 5, 12, 12, 12, 12. Mouse clicks
on the keys and keyboard input both reach the Calculator and compute the result.

XamlShim 0.3.4 (`wex-xamlshim-v0.3.4`, 59814061 bytes, SHA-256 08054ced0ee8...; the terms differ from 0.3.3 only by the version line)
fixes `Style.BasedOn`: Uno's reader fills a BasedOn it cannot resolve yet with the target type's default style, and XamlShim kept it,
so `SquareIconButtonStyle` sat on `DefaultButtonStyle` instead of `SubtleButtonStyle`. The keep-on-top (U+EE49) and history (U+E81C)
buttons then drew their glyphs in Selawik at 14 with the default padding, through a fallback font, small and broken. With 0.3.4 they
use `CalculatorIcons.ttf` at 16 with padding 0, as on Windows (11 BasedOn links corrected in the App resources, 4 in pages); clicks
and keys still compute 7 + 5 = 12. The window title "Calculator" (not `CalculatorApp.exe`) comes from Wine `claude/appinfo-window-title`
(AppInfo.Current). Lab note: a `claude/quick.tar` left in the U1 guest is swapped over the base's component by every quick run, so it
must hold the shim under test or be absent.

XamlShim 0.3.5 (`wex-xamlshim-v0.3.5`; `xamlshim-0.3.5-win-x64.zip` 59814863 bytes, SHA-256 3448ab995414..., and the new
`xamlshim-0.3.5-win-x86.zip` 56024178 bytes, SHA-256 f4d80bef569c..., for 32-bit applications; terms SHA-256 dad26bfa5553...)
hands boxed values out as `IReference<T>`. Before, `ToggleButton.IsChecked` returned Wine's `IPropertyValue`, whose slot 6 is
`get_Type`: the caller's `get_Value` wrote 11 (`PropertyType_Boolean`) into its bool, so `IsChecked` read as true whatever
its value. The Calculator on the release zip (s1174b): clicks and keys compute 7 + 5 = 12. `uwp-xaml` pins both zips;
setup installs x86 into `Xaml\x86` and registers it in the 32-bit view (`docs/uwp/PLAN_XAML.md`, "32-bit applications").
The terms text of 0.3.5 differs from 0.3.4's, so its digest moved: a machine that accepted the earlier terms shows them
again, and the upgrade waits until they are accepted. A version without x86 removes the 32-bit view's classes and
`ComponentPath` along with `Xaml\x86`.

XamlShim 0.3.6 (`wex-xamlshim-v0.3.6`, uno-uwp 1108e06d0c; `xamlshim-0.3.6-win-x64.zip` 59814696 bytes, SHA-256
4b8cf08fa06c..., `xamlshim-0.3.6-win-x86.zip` 56024020 bytes, SHA-256 3592f408397f..., terms SHA-256 b572fdcc4af8...)
registers a dependency property whose owner already has one of that name as a new, distinct property, as Windows does
(BNPAD-24: Snipping Tool registers one twice in its DllMain). Its terms digest moved too, so the upgrade shows the terms
again.

XamlShim 0.3.7 (`wex-xamlshim-v0.3.7`, uno-uwp 698b726324; `xamlshim-0.3.7-win-x64.zip` 59890050 bytes, SHA-256
d1b2b87f9333..., `xamlshim-0.3.7-win-x86.zip` 56099320 bytes, SHA-256 e665f01fd6f5..., terms SHA-256 03fd70ea5292...)
adds XAML Islands (`WindowsXamlManager`, `DesktopWindowXamlSource`; BNPAD-26) and the ink control stand-ins (BNPAD-29):
Snipping Tool shows its window. Calculator still opens its Standard view with the release candidate (U1, s1174b). Its
terms digest moved, so the upgrade shows the terms again.

XamlShim 0.3.8 (`wex-xamlshim-v0.3.8`, uno-uwp 0a55fc38d5; `xamlshim-0.3.8-win-x64.zip` 59894116 bytes, SHA-256
522428b34eaf..., `xamlshim-0.3.8-win-x86.zip` 56103366 bytes, SHA-256 6e2538315f55..., terms SHA-256 4a3a8bf10c1f...)
fixes Snipping Tool's toolbar row (BNPAD-26): font family lists fall back per family to the app's own fonts, template
clips bound to the templated parent follow it, element-form relative-source bindings keep their source, and the "..."
button shows all three dots. Calculator still opens its Standard view with no first-chance exceptions (U1). Its terms
digest moved, so the upgrade shows the terms again.

XamlShim 0.3.9 (`wex-xamlshim-v0.3.9`, uno-uwp 9c281a20aa; `xamlshim-0.3.9-win-x64.zip` 59928153 bytes, SHA-256
e9c32b01e8a8..., `xamlshim-0.3.9-win-x86.zip` 56137484 bytes, SHA-256 a9cc6edc1212..., terms SHA-256 1271f00dcd31...)
shows Snipping Tool's capture overlay (BNPAD-32 step 3): `SoftwareBitmapSource`, `x:Load`, `SurfaceImageSource`,
object results typed as their declared interface (ends an intermittent fail-fast), no window region on the island
window, and `DesktopWindowXamlSource.HasFocus`. Calculator still opens its Standard view with no first-chance
exceptions (U1 build u13, 2026-12-11). Its terms digest moved, so the upgrade shows the terms again.

XamlShim 0.3.10 (`wex-xamlshim-v0.3.10`, uno-uwp e6504cafad; `xamlshim-0.3.10-win-x64.zip` 59983981 bytes, SHA-256
2264928c173a..., `xamlshim-0.3.10-win-x86.zip` 56193227 bytes, SHA-256 ebbb295056c3..., terms SHA-256 ef31910b9be8...)
loads Snipping Tool's selection overlay and takes a drag to the end (`RectHelper`, `PathSegmentCollection`,
`UIElement.ActualSize`/`ActualOffset`). Setters the application connects (`x:ConnectionId`) keep a writable `Value`
after sealing, as on Windows; other sealed setters, and `Property`/`Target` of every sealed setter, fail with
`E_ACCESSDENIED`. `Windows.UI.Composition` is reached only through `ElementCompositionPreview`.
`XamlShim.exe --selftest FILE` checks these rules: 14/14 from both release zips (x64, x86) on Windows 11. Calculator
still opens its Standard view with no first-chance exceptions (U1 build u13, 2026-12-12). Its terms digest moved, so
the upgrade shows the terms again.

XamlShim 0.3.11 (`wex-xamlshim-v0.3.11`, uno-uwp adfb1ea671; `xamlshim-0.3.11-win-x64.zip` 59985814 bytes, SHA-256
afe38363c03b..., `xamlshim-0.3.11-win-x86.zip` 56195091 bytes, SHA-256 a34c05d14d1f..., terms SHA-256 43efc92e0d3e...)
gives Snipping Tool's editor its canvas: a `SurfaceImageSource` is backed in its top-left 4096x4096 pixels (BNPAD-38).
`BeginDraw` wholly outside the backing fails with E_NOTIMPL, across its edge shows the inside part, past the source is
E_INVALIDARG as on Windows; an `ImageBrush` over such a source keeps the backing in place. `XamlShim.exe --selftest
FILE`: 23/23 from both release zips (x64, x86) on Windows 11. Its terms digest moved, so the upgrade shows the terms
again.

XamlShim 0.3.12 (`wex-xamlshim-v0.3.12`, uno-uwp 3cf2811ddc; `xamlshim-0.3.12-win-x64.zip` 59995472 bytes, SHA-256
86d767458419..., `xamlshim-0.3.12-win-x86.zip` 56204700 bytes, SHA-256 b86d9ac93d99..., terms SHA-256 88a5e39c78ca...)
gives Snipping Tool its pen (BNPAD-35, with Wine `claude/ink-stroke-builder`): `InkCanvas` takes a press over the canvas
ahead of the XAML tree and feeds Wine's InkPresenter; the manipulation events' arguments have their own classes.
`XamlShim.exe --selftest FILE`: 23/23 from both release zips (x64, x86) on Windows 11. Its terms digest moved, so the
upgrade shows the terms again.

### 2026-12-16, side by side with Windows: Graphing draws (uno-uwp 7972831e42, no release yet)

18 steps of Calculator 11.2607.0.0 (x64) on Windows 11 and on Wine, dark theme, compared as screenshots (U1 build b14
with the Wine branches below; only Graphing needs them).

Fixed in XamlShim (`wex/calc-parity`):
- the keypad stays enabled after another mode was shown; sine 30 gives 0.5; the page has its background without Mica;
- Graphing has its small-window layout, and its axes and grid are drawn: `SwapChainPanel` shows the swap chain the
  application presents to. Entering an equation and drawing its curve has not been tried.

Wine branches Graphing needs: `claude/api-information`, `claude/data-transfer-manager`, `claude/swapchain-matrix`,
`claude/display-information`, `claude/d3d11-3-texture`.

Open differences:
- the accent colour, a lighter font weight, and the window has Wine's title bar above the application's own;
- opening Graphing focuses the navigation button; Windows focuses the graph/equation switch;
- the subscript in "sin₀" is missing;
- the `DataContextChanged` handlers of three text blocks return E_NOINTERFACE (nothing seen on screen yet);
- one of 15 runs ended at start inside the .NET runtime (80131506); cause unknown.

32-bit: there is no x86 Calculator package in the lab. `XamlShim.exe --selftest FILE`, which now presents two frames to
a `SwapChainPanel`, passes 32/32 for x64 and x86, on Windows 11 and on Wine (b14).
